/* 通用无线会话层：FIFO、ACK 门控、模式/槽位切换、STATUS 与 RAW。
 *
 * 本文件不出现任何模组命令字：请求编码、STATUS 解析、report_id 映射、
 * 队列项分类都经 wb_module 能力表转交，换模组不需要改这里。
 */
#include <string.h>
#include "wb_session.h"
#include "wb_host.h"
#include "wb_transport.h"
#include "wb_module.h"
#include "action.h"

#define WB_CFG (wb_board_get_config())
#define WB_OPS (wb_board_get_ops())

#ifndef WB_TX_QUEUE_SIZE
#    define WB_TX_QUEUE_SIZE 32u
#endif
/* 诊断计数器（SWD/测试可读）；小板可 -DWB_DIAG_STATS=0 省 RAM。 */
#ifndef WB_DIAG_STATS
#    define WB_DIAG_STATS 1
#endif
#if WB_DIAG_STATS
#    define WB_STAT_INC(v) (++(v))
#else
#    define WB_STAT_INC(v) ((void)0)
#endif
#ifndef WB_WL_POLL_MS
#    define WB_WL_POLL_MS 1000u
#endif
#ifndef WB_IDLE_SLEEP_MS
#    define WB_IDLE_SLEEP_MS 300000u
#endif
#ifndef WB_BATT_PERIOD_MS
#    define WB_BATT_PERIOD_MS 1000u
#endif
#ifndef WB_BATT_LOW_PCT
#    define WB_BATT_LOW_PCT 20u
#endif
#ifndef WB_BATT_CRIT_PCT
#    define WB_BATT_CRIT_PCT 5u
#endif
_Static_assert(WB_TX_QUEUE_SIZE >= 7u && WB_TX_QUEUE_SIZE <= 255u, "TX queue size");

/* 小板常见报告最多34字节；长命令共享扩展尾部，保留64字节帧支持。 */
#if WB_TX_QUEUE_SIZE <= 8u
#    define WB_TX_INLINE_LEN (WB_REPORT_NKRO_LEN + 3u)
#    define WB_TX_LONG_SLOTS 2u
#else
#    define WB_TX_INLINE_LEN WB_MAX_PAYLOAD
#    define WB_TX_LONG_SLOTS 0u
#endif
#define WB_NO_REQ 0xFFu /* 队列项不是逻辑请求（HID/RAW/兼容命令） */

typedef struct {
    uint8_t type, seq, len;
    uint8_t slot; /* 长帧占用的尾部槽号，仅在WB_TX_LONG_SLOTS>0时有效 */
    uint8_t req;  /* 产生该帧的逻辑请求；WB_NO_REQ表示无 */
    uint8_t mode; /* SET_MODE的逻辑目标，随队列项绑定，不解释模组载荷 */
    uint8_t payload[WB_TX_INLINE_LEN];
} wb_tx_frame_t;
static wb_tx_frame_t s_tx[WB_TX_QUEUE_SIZE];
#if WB_TX_LONG_SLOTS
static uint8_t s_tx_tail[WB_TX_LONG_SLOTS][WB_MAX_PAYLOAD - WB_TX_INLINE_LEN];
static uint8_t s_tx_slots; /* 已占用槽位图 */
#endif
static uint8_t s_tx_count;
static bool s_tx_waiting_ack;
static uint32_t s_tx_sent_ms;
static bool s_tx_active;
static uint32_t s_tx_recovery_ms;
/* 永久拒绝后的探测恢复：直接发GET_STATUS，不占队首也不参与ACK匹配。 */
static uint32_t s_probe_ms;
static uint8_t s_err_repeat, s_err_seq;
static bool s_blocked;
/* 无线SET_MODE受理后还需GET_STATUS成功ACK及随后STATUS，才能释放HID。 */
static bool s_mode_pending, s_mode_accepted, s_mode_ready, s_ready_probe_sent;
static uint8_t s_pending_mode, s_pending_mode_seq, s_ready_probe_seq; /* 逻辑目标及屏障序号 */
static uint32_t s_mode_fail_ms; /* 切换被拒后的重试冷却，防止每tick重发 */
/* 失联判定与模块硬复位(仅板级接了nreset_line时生效)。 */
static bool s_comm_lost;
static uint8_t s_hw_reset_stage;
static uint32_t s_hw_reset_ms;
volatile uint8_t wb_tx_error;
volatile uint8_t wb_tx_blocked, wb_comm_lost;
#if WB_DIAG_STATS
volatile uint32_t wb_tx_overflow;
volatile uint32_t wb_raw_dropped;
volatile uint32_t wb_hid_dropped;
volatile uint32_t wb_command_dropped;
volatile uint32_t wb_tx_recoveries, wb_tx_busy, wb_tx_rejected;
volatile uint32_t wb_dbg_frames;
volatile uint16_t wb_hw_resets;
#endif
#define WB_ACK_TIMEOUT_MS 120u
#define WB_UART_RECOVERY_MS 1000u
#define WB_PROBE_MS 2000u
#define WB_LINK_TIMEOUT_MS 1000u
#define WB_ERR_MAX_REPEAT 3u
#define WB_HW_RESET_LOW_MS 10u
#define WB_HW_RESET_SETTLE_MS 100u
#define WB_HW_RESET_COOLDOWN_MS 10000u
static bool s_inited, s_wireless_path, s_offline, s_status_seen;
static bool s_power_off, s_restore_pending;
static uint8_t s_restore_mode, s_restore_profile;
static bool s_raw_rx_guard;
static uint32_t s_raw_rx_guard_ms;
static bool s_pending_pair, s_pair_mode_sent;
static uint8_t s_pair_mode;
static uint8_t s_mode = WB_MODE_BLE, s_hw_last = 0xFFu;
static uint8_t s_hw_wireless_mode = WB_MODE_BLE;
static uint8_t s_link, s_profile = 1u, s_led, s_batt_pct;
static uint8_t s_state, s_intent, s_tag;
static uint16_t s_batt_mv;
static bool s_charging, s_batt_known, s_pair_prev;
static uint32_t s_last_key_ms, s_last_poll_ms, s_last_batt_ms;
static uint32_t s_idle_offline_ms = WB_IDLE_SLEEP_MS;

uint8_t wb_report_len(wb_hid_t kind) {
    static const uint8_t lengths[WB_HID_COUNT] = {WB_REPORT_KBD_LEN, WB_REPORT_NKRO_LEN,
                                                 WB_REPORT_MOUSE_LEN, WB_REPORT_CONSUMER_LEN,
                                                 WB_REPORT_SYSTEM_LEN};
    return kind < WB_HID_COUNT ? lengths[kind] : 0u;
}

static bool board_usb_present(void) {
    return WB_OPS->usb_present && WB_OPS->usb_present();
}
static uint8_t hw_mode(void) {
    if (board_usb_present()) {
        return WB_MODE_USB;
    }
    if (WB_CFG->mode_line != PAL_NOLINE && palReadLine(WB_CFG->mode_line)) {
        return WB_MODE_2G4;
    }
    return s_hw_wireless_mode == WB_MODE_2G4 ? WB_MODE_2G4 : WB_MODE_BLE;
}
static uint8_t max_profile(void) {
    uint8_t n = WB_CFG->max_ble_profile;
    if (n == 0u || n > wb_module.max_profiles) {
        n = wb_module.max_profiles;
    }
    return n;
}

static void emit_state(void);
static void mode_commit(uint8_t mode);
static void module_reset_poll(uint32_t now);
static void release_wireless_host(void);

static bool tx_push(const wb_mod_frame_t *fr, uint8_t req) {
    uint8_t slot = 0xFFu;
    if (s_tx_count == WB_TX_QUEUE_SIZE) {
        WB_STAT_INC(wb_tx_overflow);
        return false;
    }
#if WB_TX_LONG_SLOTS
    if (fr->len > WB_TX_INLINE_LEN) {
        /* 每个长帧独占尾部槽；槽满才拒绝，不影响第二个长命令。 */
        for (uint8_t i = 0u; i < WB_TX_LONG_SLOTS; ++i) {
            if (!(s_tx_slots & (1u << i))) {
                slot = i;
                s_tx_slots |= (uint8_t)(1u << i);
                break;
            }
        }
        if (slot == 0xFFu) {
            WB_STAT_INC(wb_tx_overflow);
            return false;
        }
    }
#endif
    wb_tx_frame_t *f = &s_tx[s_tx_count++];
    f->type = fr->type;
    f->seq = wb_seq_next();
    f->len = fr->len;
    f->slot = slot;
    f->req = req;
    if (fr->len) {
        uint8_t inline_len = fr->len > WB_TX_INLINE_LEN ? WB_TX_INLINE_LEN : fr->len;
        memcpy(f->payload, fr->payload, inline_len);
#if WB_TX_LONG_SLOTS
        if (slot != 0xFFu) {
            memcpy(s_tx_tail[slot], &fr->payload[WB_TX_INLINE_LEN], fr->len - WB_TX_INLINE_LEN);
        }
#endif
    }
    return true;
}
static void tx_frame_payload(const wb_tx_frame_t *f, uint8_t *out) {
    uint8_t inline_len = f->len > WB_TX_INLINE_LEN ? WB_TX_INLINE_LEN : f->len;
    memcpy(out, f->payload, inline_len);
#if WB_TX_LONG_SLOTS
    if (f->len > WB_TX_INLINE_LEN && f->slot < WB_TX_LONG_SLOTS) {
        memcpy(&out[WB_TX_INLINE_LEN], s_tx_tail[f->slot], f->len - WB_TX_INLINE_LEN);
    }
#else
    (void)inline_len;
#endif
}
static void tx_pop_head(void) {
    if (!s_tx_count) { return; }
#if WB_TX_LONG_SLOTS
    if (s_tx[0].len > WB_TX_INLINE_LEN && s_tx[0].slot < WB_TX_LONG_SLOTS) {
        s_tx_slots &= (uint8_t)~(1u << s_tx[0].slot);
    }
#endif
    --s_tx_count;
    memmove(&s_tx[0], &s_tx[1], s_tx_count * sizeof(s_tx[0]));
    if (!s_tx_count) {
        s_tx_active = false; /* 空队列不保留恢复计时，避免空闲后首帧先重启串口 */
    }
}
static void tx_flush(void) {
    if (!s_tx_count || wb_tx_error) { return; }
    uint32_t now = wb_now_ms();
    if (!s_tx_active) {
        s_tx_active = true;
        s_tx_recovery_ms = now;
    }
    if ((uint32_t)(now - s_tx_recovery_ms) >= WB_UART_RECOVERY_MS) {
        /* 只恢复本地 UART，保留原帧与序号，不复位对端去重状态。 */
        wb_uart_restart();
        WB_STAT_INC(wb_tx_recoveries);
        s_tx_recovery_ms = now;
        s_tx_sent_ms = now;
        return;
    }
    if (s_tx_waiting_ack &&
        (uint32_t)(now - s_tx_sent_ms) < WB_ACK_TIMEOUT_MS) { return; }
    /* 超时只重发同一序号的队首帧，不越过未确认的帧。 */
    uint8_t payload[WB_MAX_PAYLOAD];
    tx_frame_payload(&s_tx[0], payload);
    if (wb_uart_send(s_tx[0].type, s_tx[0].seq, payload, s_tx[0].len)) {
        s_tx_waiting_ack = true;
        s_tx_sent_ms = wb_now_ms();
    }
}
static bool tx_keep_on_mode(uint8_t i) {
    /* 已完整发送的帧必须等ACK，模式切换也不能跳过。 */
    if (i == 0u && s_tx_waiting_ack) { return true; }
    return wb_module.classify(s_tx[i].type, s_tx[i].payload, s_tx[i].len) == WB_TX_KEEP;
}
static void tx_clear_old_path(void) {
    wb_uart_cancel_pending();
    s_raw_rx_guard_ms = wb_now_ms();
    s_raw_rx_guard = true;
    uint8_t keep = 0u;
    bool    dropped_set_mode = false;
    for (uint8_t i = 0u; i < s_tx_count; ++i) {
        if (i == 0u && s_tx_waiting_ack) {
            s_tx[keep++] = s_tx[i]; /* 在途帧必须等到ACK */
            continue;
        }
        switch (wb_module.classify(s_tx[i].type, s_tx[i].payload, s_tx[i].len)) {
            case WB_TX_DROP_HID: WB_STAT_INC(wb_hid_dropped); break;
            case WB_TX_DROP_RAW: WB_STAT_INC(wb_raw_dropped); break;
            case WB_TX_DROP:
                if (s_tx[i].req == WB_REQ_SET_MODE) { dropped_set_mode = true; }
                WB_STAT_INC(wb_command_dropped);
                break;
            default: s_tx[keep++] = s_tx[i]; break;
        }
    }
    s_tx_count = keep;
    if (dropped_set_mode && !(s_tx_count > 0u && s_tx[0].req == WB_REQ_SET_MODE)) {
        /* 只丢弃了 SET_MODE 且没有新的 SET_MODE 接替：清掉待确认目标，
         * 否则 s_mode_pending 会永久卡住 tx_idle()/ready()。 */
        s_mode_pending = false;
        s_pending_pair = false;
        s_pair_mode_sent = false;
    }
#if WB_TX_LONG_SLOTS
    /* 帧结构随压缩一起搬移，槽位归属不变，只需按剩余帧重建占用图。 */
    s_tx_slots = 0u;
    for (uint8_t i = 0u; i < s_tx_count; ++i) {
        if (s_tx[i].len > WB_TX_INLINE_LEN && s_tx[i].slot < WB_TX_LONG_SLOTS) {
            s_tx_slots |= (uint8_t)(1u << s_tx[i].slot);
        }
    }
#endif
    if (!s_tx_waiting_ack) {
        s_tx_active = false;
        wb_tx_error = 0u;
        s_err_repeat = 0u;
        s_blocked = false;
        s_probe_ms = 0u;
    }
    wb_host_clear_pending();
}

bool wb_request(wb_req_t req, const uint8_t *arg, uint8_t arglen) {
    wb_mod_frame_t fr;
    if (!s_inited || s_power_off || req >= WB_REQ_COUNT ||
        !wb_module.build(req, arg, arglen, &fr) || !tx_push(&fr, (uint8_t)req)) {
        WB_STAT_INC(wb_command_dropped);
        return false;
    }
    if (req == WB_REQ_SET_MODE) {
        s_tx[s_tx_count - 1u].mode = arg[0];
    }
    return true;
}

bool wb_cmd_enqueue(uint8_t cmd, const uint8_t payload[], uint8_t len) {
    wb_mod_frame_t fr;
    if (!s_inited || s_power_off || (len && !payload) ||
        !wb_module.build_cmd(cmd, payload, len, &fr) || !tx_push(&fr, WB_NO_REQ)) {
        WB_STAT_INC(wb_command_dropped);
        return false;
    }
    return true;
}
void wb_cmd(uint8_t cmd, const uint8_t payload[], uint8_t len) {
    (void)wb_cmd_enqueue(cmd, payload, len);
}

static bool set_offline(bool offline) {
    uint8_t p = offline ? 1u : 0u;
    if (s_offline == offline) {
        return true;
    }
    if (!wb_request(WB_REQ_OFFLINE, &p, 1u)) {
        return false;
    }
    s_offline = offline;
    return true;
}
uint16_t wb_tx_raw(const uint8_t payload[], uint8_t len) {
    wb_mod_frame_t fr;
    if (!s_inited || s_mode_pending || !s_wireless_path || !payload ||
        len != wb_module.raw_max_len || !set_offline(false) ||
        !wb_module.build_raw(payload, len, &fr) || !tx_push(&fr, WB_NO_REQ)) {
        WB_STAT_INC(wb_raw_dropped);
        return 0u;
    }
    s_last_key_ms = wb_now_ms();
    return len;
}
uint16_t wb_tx_hid(wb_hid_t kind, const uint8_t payload[], uint8_t len) {
    wb_mod_frame_t fr;
    if (s_mode_pending || !s_wireless_path || kind >= WB_HID_COUNT || len != wb_report_len(kind) ||
        !payload || !set_offline(false) ||
        !wb_module.build_hid(kind, payload, len, &fr) || !tx_push(&fr, WB_NO_REQ)) {
        WB_STAT_INC(wb_hid_dropped);
        return 0u;
    }
    s_last_key_ms = wb_now_ms();
    return len;
}

/* 模式切换前释放旧链路：所有报告清零，再切链路与主机驱动。 */
static void release_wireless_host(void) {
    static const uint8_t zero[WB_REPORT_NKRO_LEN] = {0};
    for (uint8_t kind = 0u; kind < WB_HID_COUNT; ++kind) {
        (void)wb_tx_hid((wb_hid_t)kind, zero, wb_report_len((wb_hid_t)kind));
    }
}

static void emit_state(void) {
    if (WB_OPS->on_state) {
        wb_state_t st = {.mode = s_mode, .link = s_link, .profile = s_profile,
                         .wl = wb_wl(), .led = s_led, .batt_mv = s_batt_mv,
                         .batt_pct = s_batt_pct, .charging = s_charging,
                         .state = s_state, .intent = s_intent, .tag = s_tag};
        WB_OPS->on_state(&st);
    }
}
/* SET_MODE确认后一次性生效：主机驱动切换会释放按键，顺序与旧实现一致。 */
static void mode_commit(uint8_t mode) {
    s_mode = mode;
    s_link = 0u;
    s_wireless_path = false;
    wb_host_use_wireless(mode != WB_MODE_USB);
    s_wireless_path = mode != WB_MODE_USB;
    wb_host_end_startup();
    s_last_key_ms = wb_now_ms();
    s_mode_pending = s_mode_accepted = s_mode_ready = s_ready_probe_sent = false;
    s_mode_fail_ms = 0u;
    /* 记录与模式切换一致的硬件期望，避免下一次 wb_task() 误判 hw 变化
     * 再发一次 SET_MODE（会无条件释放按键并清空待发 HID/RAW）。
     * 只有板级期望模式已同步到目标时才记，避免测试/旧板未调用
     * wb_set_hw_wireless_mode() 时被误判为需要再切一次。 */
    if (hw_mode() == mode) {
        s_hw_last = mode;
    }
    emit_state();
}
void wb_mode_request(uint8_t mode) {
    uint8_t target;
    bool pair = mode == WB_MODE_BLE_PAIR || mode == WB_MODE_2G4_PAIR;
    switch (mode) {
        case WB_MODE_USB: target = WB_MODE_USB; break;
        case WB_MODE_BLE:
        case WB_MODE_BLE_PAIR: target = WB_MODE_BLE; break;
        case WB_MODE_2G4:
        case WB_MODE_2G4_PAIR: target = WB_MODE_2G4; break;
        default: return;
    }
    if (!s_inited || s_power_off) {
        return;
    }
    /* 同目标已在途：避免每个tick重复入队SET_MODE，但不要丢掉配对意图。 */
    if (s_mode_pending && s_pending_mode == target) {
        if (pair) {
            s_pending_pair = true;
            s_pair_mode = target;
            s_pair_mode_sent = (s_mode == target);
        }
        return;
    }
    /* 已经在目标无线模式且不是配对请求：不再发重复 SET_MODE（避免清空队列/释放按键）。 */
    if (!pair && !s_mode_pending && s_wireless_path && s_mode == target) {
        return;
    }
    if (s_mode_fail_ms && (uint32_t)(wb_now_ms() - s_mode_fail_ms) < 1000u) {
        return; /* 刚被拒绝，1秒内不再重试 */
    }
    /* 取消部分帧并清理旧链路HID/RAW及冲突控制。
     * 旧无线链路的全释放在SET_MODE之前发送，VIA事务不得跨模式。 */
    uint8_t keep = 0u;
    for (uint8_t i = 0u; i < s_tx_count; ++i) {
        keep += tx_keep_on_mode(i);
    }
    uint8_t needed = (s_wireless_path ? 5u : 0u) + 1u + (s_offline ? 1u : 0u);
    if ((uint16_t)keep + needed > WB_TX_QUEUE_SIZE) {
        WB_STAT_INC(wb_tx_overflow);
        WB_STAT_INC(wb_command_dropped);
        return;
    }
    tx_clear_old_path();
    (void)set_offline(false);
    s_pending_pair = pair;
    s_pair_mode_sent = false;
    s_pair_mode = target;
    if (s_wireless_path && !s_mode_pending) {
        release_wireless_host();
    } else if (!s_wireless_path && !wb_host_starting()) {
        clear_keyboard(); /* 切换前释放直连USB主机 */
    }
    (void)wb_request(WB_REQ_SET_MODE, &target, 1u);
    /* 零报告仍走旧链路；无线目标在受理ACK、fresh探测ACK及STATUS后提交。 */
    s_mode_pending = true;
    s_pending_mode = target;
    s_pending_mode_seq = s_tx[s_tx_count - 1u].seq;
    s_mode_accepted = s_mode_ready = s_ready_probe_sent = false;
    if (target != WB_MODE_USB && !wb_host_starting()) {
        wb_host_begin_startup();
    }
}
void wb_pair(void) {
    if (s_wireless_path) {
        wb_mode_request(s_mode == WB_MODE_2G4 || s_mode == WB_MODE_2G4_PAIR
                            ? WB_MODE_2G4_PAIR : WB_MODE_BLE_PAIR);
    }
}

void wb_on_frame(const wb_frame_t *f) {
    if (!s_inited || s_power_off) {
        return;
    }
    wb_uart_note_rx();
    WB_STAT_INC(wb_dbg_frames);
    wb_frame_role_t role = wb_module.role(f);
    if (role == WB_ROLE_ACK) {
        uint8_t ack_type = 0u, ack_seq = 0u, ack_status = 0u;
        if (!wb_module.parse_ack(f, &ack_type, &ack_seq, &ack_status) ||
            !s_tx_waiting_ack || !s_tx_count ||
            ack_type != s_tx[0].type || ack_seq != s_tx[0].seq) { return; }
        if (ack_status != 0u) {
            wb_uart_cancel_pending();
            if (ack_status == WB_ECODE_BUSY || ack_status == WB_ECODE_TIMEOUT) {
                WB_STAT_INC(wb_tx_busy);
                s_tx_sent_ms = wb_now_ms();
                s_tx_recovery_ms = s_tx_sent_ms;
            } else {
                /* 永久拒绝：HID/RAW 立即丢帧；逻辑命令连续拒绝到上限后丢帧，
                 * 否则任意一帧被永久拒绝都会把整个发送队列死死阻塞。 */
                uint32_t now = wb_now_ms();
                WB_STAT_INC(wb_tx_rejected);
                wb_tx_error = ack_status;
                s_tx_waiting_ack = false; /* 已不在此帧的确认窗口内 */
                if (s_tx[0].req == WB_REQ_SET_MODE && s_tx[0].seq == s_pending_mode_seq) {
                    /* 模式切换被拒：撤销待确认目标，不切换主机驱动。 */
                    s_mode_pending = s_mode_accepted = s_mode_ready = s_ready_probe_sent = false;
                    wb_host_end_startup();
                    wb_host_use_wireless(s_wireless_path);
                    s_pending_pair = false;
                    s_pair_mode_sent = false;
                    s_mode_fail_ms = now ? now : 1u;
                }
                if (s_err_seq == s_tx[0].seq) {
                    if (s_err_repeat < 0xFFu) { ++s_err_repeat; }
                } else {
                    s_err_seq = s_tx[0].seq;
                    s_err_repeat = 1u;
                }
                if (s_tx[0].req == WB_NO_REQ || s_err_repeat >= WB_ERR_MAX_REPEAT) {
                    if (s_mode_pending && s_ready_probe_sent &&
                        s_tx[0].req == WB_REQ_GET_STATUS && s_tx[0].seq == s_ready_probe_seq) {
                        /* 屏障永久失败：撤销切换而非发布目标ready，恢复旧主机路径。 */
                        s_mode_pending = s_mode_accepted = s_mode_ready = s_ready_probe_sent = false;
                        s_pending_pair = s_pair_mode_sent = false;
                        s_restore_pending = false;
                        s_mode_fail_ms = now ? now : 1u;
                        wb_host_end_startup();
                        wb_host_clear_pending();
                        wb_host_use_wireless(s_wireless_path);
                    }
                    tx_pop_head();
                    wb_tx_error = 0u;
                    wb_tx_blocked = 0u;
                    s_err_repeat = 0u;
                    s_err_seq = 0u;
                    s_blocked = false;
                    s_probe_ms = 0u;
                    if (!s_tx_count) { s_tx_active = false; }
                } else {
                    s_blocked = false;
                    wb_tx_blocked = 0u;
                    s_probe_ms = now; /* 到点后绕过队首探测模块活性 */
                }
            }
            return;
        }
        wb_tx_error = 0u;
        wb_tx_blocked = 0u;
        s_err_repeat = 0u;
        s_blocked = false;
        s_probe_ms = 0u;
        s_tx_active = false;
        wb_uart_cancel_pending(); /* 晚到ACK可能撞上部分重发，取消其后缀。 */
        if (s_tx[0].req == WB_REQ_SET_MODE && s_tx[0].seq == s_pending_mode_seq) {
            /* 只处理仍为当前切换的队列项，旧A的ACK不能提交或清除后续B。 */
            uint8_t target = s_tx[0].mode;
            if (target == WB_MODE_USB) {
                mode_commit(target);
            } else {
                s_mode_accepted = true;
            }
            if (s_pending_pair && target == s_pair_mode) {
                s_pair_mode_sent = true;
            }
        } else if (s_tx[0].req == WB_REQ_GET_STATUS && s_ready_probe_sent &&
                   s_tx[0].seq == s_ready_probe_seq) {
            s_mode_ready = true;
        }
        s_tx_waiting_ack = false;
        tx_pop_head();
        if (s_mode_pending && s_mode_accepted && !s_ready_probe_sent &&
            wb_request(WB_REQ_GET_STATUS, NULL, 0u)) {
            /* 探测紧跟SET_MODE，复位窗口内不能先发送恢复槽位/身份命令。 */
            wb_tx_frame_t probe = s_tx[s_tx_count - 1u];
            memmove(&s_tx[1], &s_tx[0], (s_tx_count - 1u) * sizeof(s_tx[0]));
            s_tx[0] = probe;
            s_ready_probe_seq = probe.seq;
            s_ready_probe_sent = true;
        }
        return;
    }
    if (role == WB_ROLE_STATUS) {
        wb_mod_state_t st = {0};
        if (!wb_module.parse_status(f, &st)) { return; }
        if (wb_tx_error) {
            /* 活性恢复独立于ready发布：合法STATUS允许原序号重试，但不确认模式。
             * 保留连续拒绝次数，避免周期STATUS掩盖永久错误上限。 */
            wb_tx_error = 0u;
            s_probe_ms = 0u;
            s_tx_recovery_ms = wb_now_ms();
        }
        if (s_mode_pending && (!s_mode_ready || st.mode != s_pending_mode)) {
            return; /* ACK前、复位前及旧目标STATUS都不能结束启动缓存窗口。 */
        }
        if (s_restore_pending) {
            if (s_tx_count || s_tx_waiting_ack || st.mode != s_restore_mode || st.profile != s_restore_profile) {
                return;
            }
            s_restore_pending = false;
        }
        s_status_seen = true;
        s_mode = st.mode;
        s_link = st.link;
        s_profile = st.profile;
        s_led = st.led;
        s_batt_pct = st.batt_pct;
        s_batt_known = s_batt_pct <= 100u;
        s_state = st.state;
        s_intent = st.intent;
        s_tag = st.tag;
        if (s_mode_pending && st.mode == s_pending_mode) {
            /* 目标STATUS必须在复位就绪探测成功ACK之后。 */
            mode_commit(s_pending_mode);
            s_link = st.link;
        }
        if (s_pending_pair && s_pair_mode_sent && st.mode == s_pair_mode &&
            wb_request(WB_REQ_PAIR, NULL, 0u)) {
            s_pending_pair = false;
            s_pair_mode_sent = false;
        }
        emit_state();
        return;
    }
    if (role == WB_ROLE_LED) {
        bool ok = false;
        uint8_t led = wb_module.parse_led(f, &ok);
        if (!ok) { return; }
        s_led = led;
        emit_state();
        return;
    }
    if (role == WB_ROLE_RAW) {
        if (f->len != wb_module.raw_max_len || !s_wireless_path || s_offline ||
            (s_raw_rx_guard && (uint32_t)(wb_now_ms() - s_raw_rx_guard_ms) < 25u)) {
            WB_STAT_INC(wb_raw_dropped);
            return;
        }
        s_raw_rx_guard = false;
#ifdef RAW_ENABLE
        wb_host_raw_receive((uint8_t *)f->payload, f->len);
#else
        WB_STAT_INC(wb_raw_dropped);
#endif
    }
}

/* 停发期间绕过队首探测模块活性：探测帧不参与ACK匹配，收到STATUS即解除停发。 */
static void probe_poll(uint32_t now) {
    if (!wb_tx_error) {
        s_probe_ms = 0u;
        return;
    }
    if ((uint32_t)(now - s_probe_ms) < WB_PROBE_MS) {
        return;
    }
    s_probe_ms = now;
    wb_mod_frame_t fr;
    if (wb_module.build(WB_REQ_GET_STATUS, NULL, 0u, &fr)) {
        (void)wb_uart_send(fr.type, wb_seq_next(), fr.payload, fr.len);
    }
}
/* 失联判定：任何合法帧都会刷新接收时间；持续失联才升级到硬件复位。 */
static void link_check(uint32_t now) {
    /* 模组已上电且未主动离线时应持续有 STATUS，无论模式切换是否已确认；
     * 这样冷启动模组无响应时也能置 wb_comm_lost 触发上层断电重启。 */
    if (!s_inited || s_power_off || s_offline) {
        s_comm_lost = false;
        wb_comm_lost = 0u;
        return;
    }
    uint32_t age = wb_uart_rx_age_ms();
    if (age < WB_LINK_TIMEOUT_MS) {
        s_comm_lost = false;
        wb_comm_lost = 0u;
        return;
    }
    if (!s_comm_lost) {
        s_comm_lost = true;
        wb_comm_lost = 1u;
        s_link = 0u;
        emit_state();
        /* 队列里还有未确认帧时交给tx_flush的1秒恢复，避免同一窗口重复重启。 */
        if (s_tx_count == 0u) {
            wb_uart_restart();
            WB_STAT_INC(wb_tx_recoveries);
        }
    }
    if (age >= 3u * WB_LINK_TIMEOUT_MS) {
        module_reset_poll(now);
    }
}
/* 模块硬复位：非阻塞三段式，仅板级接了nreset_line时执行，10秒冷却。 */
static void module_reset_poll(uint32_t now) {
    if (WB_CFG->nreset_line == PAL_NOLINE) {
        return;
    }
    if (s_hw_reset_stage == 0u) {
        if (s_hw_reset_ms && (uint32_t)(now - s_hw_reset_ms) < WB_HW_RESET_COOLDOWN_MS) {
            return;
        }
        s_hw_reset_ms = now;
        palClearLine(WB_CFG->nreset_line);
        s_hw_reset_stage = 1u;
    } else if (s_hw_reset_stage == 1u &&
               (uint32_t)(now - s_hw_reset_ms) >= WB_HW_RESET_LOW_MS) {
        palSetLine(WB_CFG->nreset_line);
        wb_uart_restart();
        WB_STAT_INC(wb_hw_resets);
        s_hw_reset_stage = 2u;
    } else if (s_hw_reset_stage == 2u &&
               (uint32_t)(now - s_hw_reset_ms) >= WB_HW_RESET_SETTLE_MS) {
        s_hw_reset_stage = 0u;
        /* 模块重启后去重缓存为空：解除停发，队首以原序号重发一次。 */
        wb_tx_error = 0u;
        wb_tx_blocked = 0u;
        s_err_repeat = 0u;
        s_probe_ms = 0u;
    }
}

static void power_clear(void) {
    wb_uart_cancel_pending();
    s_tx_count = 0u;
#if WB_TX_LONG_SLOTS
    s_tx_slots = 0u;
#endif
    s_tx_waiting_ack = s_tx_active = false;
    s_mode_pending = s_pending_pair = s_pair_mode_sent = false;
    s_mode_accepted = s_mode_ready = s_ready_probe_sent = false;
    s_status_seen = s_restore_pending = false;
    s_link = s_led = s_state = s_intent = s_tag = 0u;
    s_offline = s_comm_lost = s_blocked = s_pair_prev = false;
    s_raw_rx_guard = false;
    s_mode_fail_ms = s_probe_ms = s_hw_reset_ms = 0u;
    s_hw_reset_stage = s_err_repeat = s_err_seq = 0u;
    wb_tx_error = wb_tx_blocked = wb_comm_lost = 0u;
    wb_host_clear_pending();
}

void wb_session_power_off(void) {
    if (!s_power_off && s_wireless_path) {
        /* 不等待 ACK；只尽力发一次各类释放，绝不发送旧队首。 */
        wb_uart_cancel_pending();
        static const uint8_t zero[WB_REPORT_NKRO_LEN] = {0};
        for (uint8_t kind = 0u; kind < WB_HID_COUNT; ++kind) {
            wb_mod_frame_t fr;
            uint8_t len = wb_report_len((wb_hid_t)kind);
            if (!wb_module.build_hid((wb_hid_t)kind, zero, len, &fr) ||
                !wb_uart_send(fr.type, wb_seq_next(), fr.payload, fr.len)) {
                break;
            }
        }
    }
    s_power_off = true;
    s_inited = true;
    s_wireless_path = false;
    wb_host_use_wireless(false);
    power_clear();
    wb_uart_stop();
    s_mode = WB_MODE_USB;
    s_hw_last = hw_mode();
    emit_state();
}

void wb_session_power_on(uint8_t mode, uint8_t profile) {
    power_clear();
    s_power_off = false;
    s_inited = true;
    wb_uart_restart();
    s_hw_last = hw_mode(); /* 显式无线覆盖 USB，直到硬件输入真正改变。 */
    s_last_key_ms = s_last_poll_ms = wb_now_ms();
    s_profile = profile >= 1u && profile <= max_profile() ? profile : 1u;
    wb_mode_request(mode);
    (void)wb_request(WB_REQ_SET_PROFILE, &s_profile, 1u);
    (void)wb_request(WB_REQ_GET_STATUS, NULL, 0u);
    s_restore_pending = true;
    s_restore_mode = mode == WB_MODE_2G4 || mode == WB_MODE_2G4_PAIR ? WB_MODE_2G4 : WB_MODE_BLE;
    s_restore_profile = s_profile;
}

void wb_init(void) {
    if (s_inited) {
        return;
    }
    if (WB_CFG->mode_line != PAL_NOLINE) {
        palSetLineMode(WB_CFG->mode_line, PAL_MODE_INPUT_PULLDOWN);
    }
    if (WB_CFG->pair_line != PAL_NOLINE) {
        palSetLineMode(WB_CFG->pair_line, PAL_MODE_INPUT_PULLDOWN);
    }
    if (WB_CFG->nreset_line != PAL_NOLINE) {
        /* 复位脚默认释放为高，只在持续失联时拉低。 */
        palSetLineMode(WB_CFG->nreset_line, PAL_MODE_OUTPUT_PUSHPULL);
        palSetLine(WB_CFG->nreset_line);
    }
    wb_uart_start();
    s_inited = true;
    s_hw_last = hw_mode();
    wb_mode_request(s_hw_last);
    (void)wb_request(WB_REQ_GET_STATUS, NULL, 0u);
}
void wb_task(void) {
    if (!s_inited) {
        wb_init();
        return;
    }
    if (!s_power_off) {
        wb_frame_t f;
        while (wb_uart_poll(&f)) {
            wb_on_frame(&f);
        }
        uint32_t now = wb_now_ms();
        uint8_t hw = hw_mode();
        if (hw != s_hw_last) {
            wb_mode_request(hw);
            if (s_mode == hw) {
                s_hw_last = hw;
            }
        }
        bool pair = WB_CFG->pair_line != PAL_NOLINE && palReadLine(WB_CFG->pair_line);
        if (pair && !s_pair_prev && s_wireless_path) {
            wb_pair();
        }
        s_pair_prev = pair;
        probe_poll(now);
        link_check(now);
        wb_host_task();
        tx_flush();
        if (now - s_last_poll_ms >= WB_WL_POLL_MS && s_tx_count == 0u &&
            wb_request(WB_REQ_GET_STATUS, NULL, 0u)) {
            s_last_poll_ms = now;
        }
    }
    uint32_t batt_now = wb_now_ms();
    if (batt_now - s_last_batt_ms >= WB_BATT_PERIOD_MS && s_tx_count < WB_TX_QUEUE_SIZE - 2u) {
        uint16_t mv = s_batt_mv;
        uint8_t pct = s_batt_pct;
        bool charging = s_charging;
        if (WB_OPS->batt_sample && WB_OPS->batt_sample(&mv, &pct, &charging)) {
            s_batt_mv = mv;
            s_batt_pct = pct;
            s_charging = charging;
            s_batt_known = pct <= 100u;
            uint8_t battery[2] = {pct, charging ? 1u : 0u};
            if (!s_power_off) { (void)wb_request(WB_REQ_BATTERY, battery, sizeof(battery)); }
        }
        s_last_batt_ms = batt_now;
    }
    if (s_power_off) { return; }
    uint32_t now = wb_now_ms();
    /* OFFLINE可由UART恢复，不调用模块SLEEP或主控STOP。 */
    (void)set_offline(s_wireless_path && !board_usb_present() && s_idle_offline_ms != 0u &&
                      now - s_last_key_ms >= s_idle_offline_ms);
}

bool wb_tx_idle(void) {
    return s_tx_count == 0u && !s_tx_waiting_ack && !s_mode_pending;
}

void wb_set_idle_offline_ms(uint32_t ms) {
    s_idle_offline_ms = ms;
}

void wb_resume(void) {
    if (!s_inited) {
        return;
    }
    (void)set_offline(false);
    s_last_key_ms = wb_now_ms();
}

bool wb_has_status(void) {
    return s_status_seen;
}

void wb_set_hw_wireless_mode(uint8_t mode) {
    s_hw_wireless_mode = (mode == WB_MODE_2G4) ? WB_MODE_2G4 : WB_MODE_BLE;
}

uint8_t wb_mode(void) { return s_mode; }
bool wb_mode_switching(void) { return s_mode_pending; }
bool wb_linked(void) { return s_link != 0u; }
uint8_t wb_led(void) { return s_led; }
uint16_t wb_batt_mv(void) { return s_batt_mv; }

uint8_t wb_batt_pct(void) { return s_batt_pct; }
bool wb_batt_charging(void) { return s_charging; }
bool wb_batt_low(void) {
    uint8_t low = WB_CFG->batt_low_pct ? WB_CFG->batt_low_pct : WB_BATT_LOW_PCT;
    return s_batt_known && s_batt_pct <= low && !wb_batt_crit();
}
bool wb_batt_crit(void) {
    uint8_t crit = WB_CFG->batt_crit_pct ? WB_CFG->batt_crit_pct : WB_BATT_CRIT_PCT;
    return s_batt_known && s_batt_pct <= crit;
}
bool wb_usb_wireless(void) { return s_wireless_path; }
bool wb_host_awake(void) { return !s_offline; }
uint8_t wb_wl(void) {
    if (s_mode == WB_MODE_USB) { return WB_WL_USB; }
    if (s_offline) { return WB_WL_SLEEP; }
    if (s_mode == WB_MODE_BLE_PAIR || (s_mode == WB_MODE_BLE && s_intent == 2u)) { return WB_WL_BLE_PAIRING; }
    if (s_mode == WB_MODE_2G4_PAIR || (s_mode == WB_MODE_2G4 && s_intent == 2u)) { return WB_WL_2G4_PAIRING; }
    return s_mode == WB_MODE_BLE ? (s_link ? WB_WL_BLE_LINKED : WB_WL_BLE_DISCONN)
                                 : (s_link ? WB_WL_2G4_LINKED : WB_WL_2G4_DISCONN);
}
bool wb_sleep_countdown(uint32_t *remaining_ms) {
    if (!s_wireless_path || s_offline || board_usb_present() || s_idle_offline_ms == 0u) { return false; }
    uint32_t idle = wb_now_ms() - s_last_key_ms;
    if (remaining_ms) { *remaining_ms = idle >= s_idle_offline_ms ? 0u : s_idle_offline_ms - idle; }
    return true;
}
uint8_t wb_profile(void) { return s_profile; }
void wb_profile_request(uint8_t profile) {
    if (profile < 1u || profile > max_profile() || s_mode_pending) { return; }
    uint8_t keep = 0u;
    for (uint8_t i = 0u; i < s_tx_count; ++i) { keep += tx_keep_on_mode(i); }
    uint8_t needed = (s_wireless_path ? 5u : 0u) + 1u + (s_offline ? 1u : 0u);
    if ((uint16_t)keep + needed > WB_TX_QUEUE_SIZE) {
        WB_STAT_INC(wb_tx_overflow);
        WB_STAT_INC(wb_command_dropped);
        return;
    }
    tx_clear_old_path();
    s_pending_pair = false;
    s_pair_mode_sent = false;
    (void)set_offline(false);
    if (s_wireless_path) {
        release_wireless_host();
    }
    if (wb_request(WB_REQ_SET_PROFILE, &profile, 1u)) {
        s_profile = profile;
        if (s_restore_pending) { s_restore_profile = profile; }
    }
}
void wb_profile_next(void) {
    wb_profile_request(s_profile >= max_profile() ? 1u : s_profile + 1u);
}
void wb_profile_prev(void) {
    wb_profile_request(s_profile <= 1u ? max_profile() : s_profile - 1u);
}
void wb_profile_unpair(void) { (void)wb_request(WB_REQ_CLEAR_BOND, NULL, 0u); }

static bool wb_usb_text_valid(const char *name, uint8_t len, uint8_t max_len) {
    bool visible = false;
    if (!name || len == 0u || len > max_len) { return false; }
    for (uint8_t i = 0u; i < len; ++i) {
        uint8_t c = (uint8_t)name[i];
        if (c < 0x20u || c > 0x7Eu) { return false; }
        if (c != ' ') { visible = true; }
    }
    return visible;
}

bool wb_set_usb_name(const char *name, uint8_t len) {
    if (!wb_usb_text_valid(name, len, wb_module.usb_text_max)) {
        WB_STAT_INC(wb_command_dropped);
        return false;
    }
    return wb_request(WB_REQ_SET_USB_NAME, (const uint8_t *)name, len);
}

bool wb_set_usb_ids(uint16_t vid, uint16_t pid) {
    if (vid == 0u || pid == 0u) {
        WB_STAT_INC(wb_command_dropped);
        return false;
    }
    uint8_t p[4] = {(uint8_t)(vid & 0xFFu), (uint8_t)(vid >> 8),
                    (uint8_t)(pid & 0xFFu), (uint8_t)(pid >> 8)};
    return wb_request(WB_REQ_SET_USB_IDS, p, sizeof(p));
}

bool wb_set_usb_manufacturer(const char *name, uint8_t len) {
    if (!wb_usb_text_valid(name, len, wb_module.usb_text_max)) {
        WB_STAT_INC(wb_command_dropped);
        return false;
    }
    return wb_request(WB_REQ_SET_USB_MANUFACTURER, (const uint8_t *)name, len);
}

bool wb_set_usb_auto_sync(bool enabled) {
    uint8_t p = enabled ? 1u : 0u;
    return wb_request(WB_REQ_SET_USB_AUTO_SYNC, &p, 1u);
}
