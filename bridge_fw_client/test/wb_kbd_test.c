/* wb_kbd 应用库主机侧自测：用桩 UART 模拟模组，验证事件/身份同步/功耗状态机/键码。 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wb_kbd.h"
#include "wb_board.h"
#include "wb_keycodes.h"
#include "wb_fr2012.h"
#include "wb_session.h"
#include "wb_host.h"
#include "wb_transport.h"
#include "host.h"
#include "quantum/keycode_config.h"

#ifndef WB_TX_QUEUE_SIZE
#    define WB_TX_QUEUE_SIZE 32u
#endif

keymap_config_t keymap_config;
/* 主机为 PE 链接器，不提供弱数据默认；这里按旧键盘方式提供板级强符号占位，
 * wb_kbd_init 会在运行时通过 wb_board_bind 覆盖。 */
const wb_board_config_t wb_board_config = {0};
const wb_board_ops_t wb_board_ops = {0};
static host_driver_t *driver;
host_driver_t *host_get_driver(void) { return driver; }
void host_set_driver(host_driver_t *value) { driver = value; }

static uint32_t now;
static uint32_t last_rx;
static bool usb;
static bool charging;
static uint32_t idle_ms;
static uint8_t batt_pct = 80u;
static uint16_t batt_mv = 3900u;
static bool batt_enabled = true;

static wb_frame_t sent[512];
static unsigned sent_count;

static wb_kbd_event_t events[256];
static unsigned event_count;

static wb_kbd_t kb;
static unsigned mcu_sleep_calls, mcu_wake_calls;

static bool batt_sample(uint16_t *mv, uint8_t *pct, bool *chg) {
    if (!batt_enabled) {
        return false;
    }
    *mv = batt_mv;
    *pct = batt_pct;
    *chg = charging;
    return true;
}

static bool usb_hook(void) { return usb; }
static uint32_t idle_hook(void) { return idle_ms; }
static void mcu_sleep_hook(void) { mcu_sleep_calls++; }
static void mcu_wake_hook(void) { mcu_wake_calls++; }

static void on_event(void *ctx, const wb_kbd_t *kbd, const wb_kbd_event_t *evt) {
    (void)ctx;
    (void)kbd;
    assert(event_count < sizeof(events) / sizeof(events[0]));
    events[event_count++] = *evt;
}

static const wb_kbd_cfg_t cfg = {
    .link = {.tx_line = 1u, .rx_line = 2u, .baud = 921600u},
    .identity = {
        .usb_vid = 0x3A27u,
        .usb_pid = 0xFFC1u,
        .usb_manufacturer = "NUTWANG",
        .usb_product = "KB-TEST",
        .ble_manufacturer = "NUTWANG",
        .ble_product = "KB-TEST-BT1",
        .ble_name = "KB-TEST",
    },
    .battery = {.sample = batt_sample, .low_pct = 20u, .crit_pct = 5u},
    .hooks = {
        .usb_present = usb_hook,
        .idle_elapsed_ms = idle_hook,
        .mcu_sleep = mcu_sleep_hook,
        .mcu_wake = mcu_wake_hook,
        .on_event = on_event,
    },
};

uint32_t wb_now_ms(void) { return now; }
static unsigned uart_stops, uart_restarts, uart_polls;
void wb_uart_start(void) {}
void wb_uart_stop(void) { ++uart_stops; }
void wb_uart_restart(void) { ++uart_restarts; }
void wb_uart_cancel_pending(void) {}
void wb_uart_note_rx(void) { last_rx = now; }
uint32_t wb_uart_rx_age_ms(void) { return now - last_rx; }
bool wb_uart_poll(wb_frame_t *out) {
    ++uart_polls;
    (void)out;
    return false;
}
static unsigned keyboard_clears;
void clear_keyboard(void) { ++keyboard_clears; }
void raw_hid_receive(uint8_t *data, uint8_t len) {
    (void)data;
    (void)len;
}
uint16_t wb_uart_send(uint8_t type, uint8_t seq, const uint8_t *pl, uint8_t len) {
    assert(sent_count < sizeof(sent) / sizeof(sent[0]));
    sent[sent_count].type = type;
    sent[sent_count].seq = seq;
    sent[sent_count].len = len;
    if (len) {
        memcpy(sent[sent_count].payload, pl, len);
    }
    sent_count++;
    return (uint16_t)(len + WB_FRAME_OVERHEAD);
}

static void acknowledge(const wb_frame_t *f) {
    wb_frame_t ack;
    memset(&ack, 0, sizeof(ack));
    ack.type = WB_TYPE_ACK;
    ack.seq = f->seq;
    ack.len = 3u;
    ack.payload[0] = f->type;
    ack.payload[1] = f->seq;
    ack.payload[2] = 0u;
    wb_on_frame(&ack);
}

/* 运行一拍应用任务，自动确认发出的帧，直到队列空闲。 */
static void run_task(uint32_t dt) {
    now += dt;
    for (unsigned guard = 0u; guard < 96u; ++guard) {
        unsigned before = sent_count;
        wb_kbd_task(&kb);
        if (sent_count > before) {
            for (unsigned i = before; i < sent_count; ++i) {
                acknowledge(&sent[i]);
            }
            continue;
        }
        if (wb_tx_idle()) {
            break;
        }
    }
}

static void inject_status(uint8_t wire, uint8_t channel, uint8_t link, uint8_t pct) {
    wb_frame_t f;
    memset(&f, 0, sizeof(f));
    f.type = WB_TYPE_STATUS;
    f.len = WB_STATUS_LEN;
    f.payload[0] = wire;
    f.payload[1] = channel;
    f.payload[2] = link;
    f.payload[3] = 0u;
    f.payload[4] = pct;
    f.payload[5] = 0u;
    f.payload[6] = 0u;
    f.payload[7] = 0x72u;
    wb_on_frame(&f);
}

static bool had_event_from(unsigned from, wb_kbd_evt_t id) {
    for (unsigned i = from; i < event_count; ++i) {
        if (events[i].id == id) {
            return true;
        }
    }
    return false;
}

/* 在 [from, sent_count) 中查找指定命令帧。 */
static const wb_frame_t *find_cmd(unsigned from, uint8_t cmd) {
    for (unsigned i = from; i < sent_count; ++i) {
        if (sent[i].type == WB_TYPE_COMMAND && sent[i].len >= 2u && sent[i].payload[0] == cmd) {
            return &sent[i];
        }
    }
    return NULL;
}

static keyrecord_t make_press(bool pressed) {
    keyrecord_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.event.pressed = pressed;
    return rec;
}

static bool module_powered;
static unsigned power_calls;
static void module_power_hook(bool on) { module_powered = on; ++power_calls; }

static void hard_power_tests(void) {
    wb_kbd_cfg_t hard = cfg;
    hard.hooks.module_power = module_power_hook;
    hard.policy.flags |= WB_KBD_POLICY_REPORT_WAKE_KEY;
    usb = true;
    idle_ms = 0u;
    assert(wb_kbd_init(&kb, &hard));
    assert(wb_kbd_restore(&kb, WB_KBD_MODE_2G4, 3u));
    unsigned mark = sent_count, polls = uart_polls;
    wb_kbd_task(&kb);
    assert(!module_powered && uart_stops && !wb_host_is_wireless());
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_USB && !wb_has_status());
    batt_pct = 63u;
    now += 1000u;
    wb_kbd_task(&kb);
    wb_kbd_snapshot_t snap;
    wb_kbd_snapshot(&kb, &snap);
    assert(snap.batt_pct == 63u && snap.profile == 3u);
    assert(sent_count == mark && uart_polls == polls);

    usb = false;
    wb_kbd_task(&kb);
    assert(module_powered && !wb_kbd_ready(&kb));
    wb_kbd_snapshot(&kb, &snap);
    assert(snap.mode == WB_KBD_MODE_2G4 && snap.profile == 3u);
    unsigned restarts = uart_restarts;
    run_task(99u);
    assert(sent_count == mark && uart_restarts == restarts);
    run_task(1u);
    assert(uart_restarts == restarts + 1u);
    const wb_frame_t *f = find_cmd(mark, WB_CMD_SET_CHANNEL);
    assert(f && f->payload[2] == 2u);
    f = find_cmd(mark, WB_CMD_SET_MODE);
    assert(f && f->payload[2] == WB_WIRE_MODE_2G4);
    inject_status(WB_WIRE_MODE_2G4, 2u, WB_LINK_CONNECTED, 63u);
    run_task(0u);
    assert(find_cmd(mark, WB_CMD_SET_USB_IDS));
    assert(wb_kbd_ready(&kb));

    /* 未确认旧报告/主机缓存不得阻止USB，且不能跨断电重放。 */
    uint8_t report[WB_REPORT_KBD_LEN] = {7u};
    assert(wb_tx_hid(WB_HID_KEYBOARD, report, sizeof(report)));
    wb_kbd_task(&kb); /* 不ACK */
    for (unsigned i = 0; i < 48u; ++i) {
        report_keyboard_t key = {.mods = 7u};
        host_get_driver()->send_keyboard(&key);
    }
    usb = true;
    wb_kbd_task(&kb);
    assert(!module_powered && !wb_host_is_wireless() && wb_tx_idle());
    assert(!wb_has_status() && !wb_linked() && !wb_led());
    mark = sent_count;
    now += 2000u;
    wb_kbd_task(&kb);
    assert(sent_count == mark);

    /* 插USB仍允许显式无线，硬件last不能每拍自动切回。 */
    wb_kbd_mode_set(&kb, WB_KBD_MODE_BLE);
    keyrecord_t rec = make_press(true);
    assert(!wb_kbd_process_record(&kb, WB_PROFILE_2, &rec));
    run_task(100u);
    f = find_cmd(mark, WB_CMD_SET_CHANNEL);
    assert(f && f->payload[2] == 1u);
    inject_status(WB_WIRE_MODE_BLE, 0u, WB_LINK_CONNECTED, 63u);
    assert(!wb_has_status()); /* 冷启动默认slot1不能覆盖请求偏好。 */
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 63u);
    run_task(0u);
    assert(module_powered && wb_host_is_wireless());
    for (unsigned i = mark; i < sent_count; ++i) { assert(sent[i].type != WB_TYPE_HID); }
    usb = false;
    run_task(100u);
    assert(wb_tx_hid(WB_HID_KEYBOARD, report, sizeof(report)));
    wb_kbd_task(&kb);
    /* 模组失联、队列等ACK时仍可直接硬断电深睡。 */
    wb_comm_lost = 1u;
    unsigned sleeps = mcu_sleep_calls;
    mark = sent_count;
    assert(wb_kbd_sleep_now(&kb));
    assert(!module_powered && mcu_sleep_calls == sleeps + 1u);
    assert(!find_cmd(mark, WB_CMD_DEEP_SLEEP) && !find_cmd(mark, WB_CMD_OFFLINE));
    rec = make_press(true);
    assert(wb_kbd_process_record(&kb, 4u, &rec));
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);
    assert(wb_host_is_wireless());
    unsigned wake_clears = keyboard_clears;
    mark = sent_count;
    report_keyboard_t wake_key = {0};
    wake_key.keys[0] = 4u;
    host_get_driver()->send_keyboard(&wake_key);
    rec = make_press(false);
    assert(wb_kbd_process_record(&kb, 4u, &rec));
    memset(&wake_key, 0, sizeof(wake_key));
    host_get_driver()->send_keyboard(&wake_key);
    wake_key.keys[0] = 5u;
    host_get_driver()->send_keyboard(&wake_key);
    memset(&wake_key, 0, sizeof(wake_key));
    host_get_driver()->send_keyboard(&wake_key);
    run_task(99u);
    assert(sent_count == mark);
    run_task(1u);
    f = find_cmd(mark, WB_CMD_SET_CHANNEL);
    assert(f && f->payload[2] == 1u);
    assert(!find_cmd(mark, WB_CMD_OFFLINE));
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 63u);
    run_task(0u);
    assert(find_cmd(mark, WB_CMD_SET_USB_IDS));
    unsigned wake_reports = 0;
    for (unsigned i = mark; i < sent_count; ++i) {
        if (sent[i].type == WB_TYPE_HID && sent[i].payload[0] == 1u) {
            assert(sent[i].payload[5] == (wake_reports == 0 ? 4u : wake_reports == 2 ? 5u : 0u));
            ++wake_reports;
        }
    }
    assert(wake_reports == 4u && keyboard_clears == wake_clears);
    assert(wb_kbd_sleep_now(&kb));
    assert(wb_kbd_wake(&kb));
    mark = sent_count;
    report_nkro_t wake_nkro = {0};
    wake_nkro.bits[0] = 0x10u;
    host_get_driver()->send_nkro(&wake_nkro);
    memset(&wake_nkro, 0, sizeof(wake_nkro));
    host_get_driver()->send_nkro(&wake_nkro);
    run_task(100u);
    for (unsigned i = mark; i < sent_count; ++i) { assert(sent[i].type != WB_TYPE_HID); }
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 63u);
    run_task(0u);
    unsigned nkro_reports = 0;
    for (unsigned i = mark; i < sent_count; ++i) {
        if (sent[i].type == WB_TYPE_HID && sent[i].payload[0] == 2u) {
            assert(sent[i].payload[4] == (nkro_reports == 0 ? 0x10u : 0u));
            ++nkro_reports;
        }
    }
    assert(nkro_reports == 2u);
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 63u);
    run_task(0u);
    wb_frame_t pairing = {0};
    pairing.type = WB_TYPE_STATUS;
    pairing.len = WB_STATUS_LEN;
    pairing.payload[0] = WB_WIRE_MODE_BLE;
    pairing.payload[1] = 1u;
    pairing.payload[4] = 63u;
    pairing.payload[6] = 2u;
    wb_on_frame(&pairing);
    assert(wb_wl() == WB_WL_BLE_PAIRING);
    pairing.payload[6] = 0u;
    wb_on_frame(&pairing);
    assert(wb_wl() == WB_WL_BLE_DISCONN);
    unsigned calls = power_calls;
    assert(wb_kbd_restart_module(&kb));
    assert(power_calls == calls + 1u && !module_powered && !wb_has_status());
    mark = sent_count;
    restarts = uart_restarts;
    run_task(19u);
    assert(!module_powered && power_calls == calls + 1u && uart_restarts == restarts);
    run_task(1u);
    assert(module_powered && power_calls == calls + 2u && uart_restarts == restarts);
    run_task(99u);
    assert(sent_count == mark && uart_restarts == restarts);
    run_task(1u);
    assert(uart_restarts == restarts + 1u && find_cmd(mark, WB_CMD_SET_CHANNEL));

    /* USB显式切换、插拔边沿及pair都取消旧重启定时器。 */
    assert(wb_kbd_restart_module(&kb));
    wb_kbd_mode_set(&kb, WB_KBD_MODE_USB);
    calls = power_calls;
    run_task(120u);
    assert(!module_powered && power_calls == calls);

    assert(wb_kbd_restart_module(&kb));
    usb = true;
    run_task(1u);
    calls = power_calls;
    run_task(120u);
    assert(!module_powered && power_calls == calls);

    assert(wb_kbd_restart_module(&kb));
    wb_kbd_mode_set(&kb, WB_KBD_MODE_2G4);
    calls = power_calls;
    run_task(20u);
    assert(module_powered && power_calls == calls);
    run_task(80u);
    assert(power_calls == calls);

    /* USB 在位时配对入口应被拒绝，不启动模组。 */
    assert(wb_kbd_restart_module(&kb));
    calls = power_calls;
    wb_kbd_pair(&kb);
    assert(!module_powered && power_calls == calls);
    usb = false;
    assert(wb_kbd_restart_module(&kb));
    wb_kbd_pair(&kb);
    calls = power_calls;
    run_task(20u);
    assert(module_powered && power_calls == calls);
    run_task(80u);
    assert(power_calls == calls);
    puts("PASS: hard power USB without ACK, battery cache, 100ms cold start, slot/identity restore, lost-module sleep");
}

int main(void) {
    unsigned mark;

    now = 100u;
    assert(wb_kbd_init(&kb, &cfg));
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);

    /* 1. 启动：下发 SET_MODE BLE，收到 STATUS 后 READY。 */
    run_task(0);
    const wb_frame_t *f = find_cmd(0u, WB_CMD_SET_MODE);
    assert(f != NULL && f->len == 3u && f->payload[2] == WB_WIRE_MODE_BLE);
    assert(!had_event_from(0u, WB_KBD_EVT_READY));

    mark = event_count;
    inject_status(WB_WIRE_MODE_BLE, 0u, WB_LINK_CONNECTED, 80u);
    run_task(0);
    assert(had_event_from(mark, WB_KBD_EVT_READY));
    assert(wb_kbd_linked(&kb));
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_BLE);
    assert(wb_kbd_link_state(&kb) == WB_KBD_WL_BLE_LINKED);
    assert(wb_kbd_batt_pct(&kb) == 80u);

    /* 2. 身份同步：按顺序逐条下发，等 ACK 再发下一条。 */
    unsigned sync_mark = 0u;
    for (unsigned i = 0u; i < sent_count; ++i) {
        if (sent[i].type == WB_TYPE_COMMAND && sent[i].payload[0] == WB_CMD_SET_BLE_BATTERY_REPORT) {
            sync_mark = i;
            break;
        }
    }
    const wb_frame_t *c0 = find_cmd(sync_mark, WB_CMD_SET_BLE_BATTERY_REPORT);
    const wb_frame_t *c1 = find_cmd(sync_mark, WB_CMD_SET_USB_IDS);
    const wb_frame_t *c2 = find_cmd(sync_mark, WB_CMD_SET_USB_MANUFACTURER);
    const wb_frame_t *c3 = find_cmd(sync_mark, WB_CMD_SET_USB_NAME);
    const wb_frame_t *c4 = find_cmd(sync_mark, WB_CMD_SET_BLE_MANUFACTURER);
    const wb_frame_t *c5 = find_cmd(sync_mark, WB_CMD_SET_BLE_PRODUCT_NAME);
    const wb_frame_t *c6 = find_cmd(sync_mark, WB_CMD_BLE_NAME);
    assert(c0 && c0->len == 3u && c0->payload[2] == 1u);
    assert(c1 && c1->payload[2] == 0x27u && c1->payload[3] == 0x3Au &&
           c1->payload[4] == 0xC1u && c1->payload[5] == 0xFFu);
    assert(c2 && c2->len == 2u + 7u && !memcmp(&c2->payload[2], "NUTWANG", 7u));
    assert(c3 && c3->len == 2u + 7u && !memcmp(&c3->payload[2], "KB-TEST", 7u));
    assert(c4 && c4->len == 2u + 7u && !memcmp(&c4->payload[2], "NUTWANG", 7u));
    assert(c5 && c5->len == 2u + 11u && !memcmp(&c5->payload[2], "KB-TEST-BT1", 11u));
    assert(c6 && c6->len == 2u + 7u && !memcmp(&c6->payload[2], "KB-TEST", 7u));

    /* 3. 电量变化：低电事件与快照。 */
    batt_pct = 15u;
    mark = event_count;
    run_task(1000u);
    assert(wb_kbd_batt_pct(&kb) == 15u);
    assert(wb_kbd_batt_low(&kb));
    assert(had_event_from(mark, WB_KBD_EVT_BATTERY_CHANGED));
    assert(had_event_from(mark, WB_KBD_EVT_BATTERY_LOW));

    /* 4. 功耗：IDLE -> STANDBY(保持链路) -> SLEEP(DEEP_SLEEP 0x51)。 */
    idle_ms = 60000u;
    run_task(1u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_IDLE);

    mark = sent_count;
    idle_ms = 300000u;
    run_task(1u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_STANDBY);
    assert(find_cmd(mark, WB_CMD_OFFLINE) == NULL); /* STANDBY 不再主动断开无线链路 */
    assert(wb_kbd_link_state(&kb) != WB_KBD_WL_SLEEP);

    mark = sent_count;
    unsigned ev_mark = event_count;
    idle_ms = 1800000u;
    run_task(1u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_SLEEP);
    f = find_cmd(mark, WB_CMD_DEEP_SLEEP);
    assert(f != NULL && f->len == 2u);
    assert(had_event_from(ev_mark, WB_KBD_EVT_SLEEP_ENTER));
    assert(mcu_sleep_calls == 1u);

    /* 5. 深睡期间不产生任何 UART 帧（否则会立即唤醒模组）。 */
    unsigned sleep_mark = sent_count;
    for (unsigned i = 0u; i < 5u; ++i) {
        now += 1000u;
        wb_kbd_task(&kb);
    }
    assert(sent_count == sleep_mark);

    /* 6. 按键唤醒：默认唤醒键被抑制，发出 GET_STATUS 作为唤醒脉冲。 */
    keyrecord_t rec = make_press(true);
    ev_mark = event_count;
    assert(!wb_kbd_process_record(&kb, 0x0004u, &rec));
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);
    assert(had_event_from(ev_mark, WB_KBD_EVT_SLEEP_EXIT));
    assert(mcu_wake_calls == 1u);
    idle_ms = 0u;
    run_task(0u);
    f = find_cmd(sleep_mark, WB_CMD_OFFLINE);
    assert(f == NULL); /* STANDBY 不再发 OFFLINE(1)，唤醒无需配对地发 OFFLINE(0) */
    assert(find_cmd(sleep_mark, WB_CMD_GET_STATUS) != NULL);

    /* 7. 唤醒防抖：guard 内不重新入睡。 */
    idle_ms = 60000u;
    run_task(100u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);
    run_task(2000u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_IDLE);
    idle_ms = 0u;
    wb_kbd_activity(&kb);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);

    /* 8. 模式键码：切 2.4G。 */
    rec = make_press(true);
    mark = event_count;
    assert(!wb_kbd_process_record(&kb, WB_KC_2G4, &rec));
    run_task(0u);
    inject_status(WB_WIRE_MODE_2G4, 0u, WB_LINK_CONNECTED, 80u);
    run_task(0u);
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_2G4);
    assert(had_event_from(mark, WB_KBD_EVT_MODE_CHANGED));

    /* 9. 槽位切换：2.4G 下按 PROFILE_2 先切 BLE，确认后再 SET_CHANNEL(1)。 */
    mark = sent_count;
    ev_mark = event_count;
    assert(!wb_kbd_process_record(&kb, WB_PROFILE_2, &rec));
    run_task(0u);
    assert(find_cmd(mark, WB_CMD_SET_MODE) != NULL);
    assert(find_cmd(mark, WB_CMD_SET_CHANNEL) == NULL); /* ACK受理不足以切槽。 */
    inject_status(WB_WIRE_MODE_BLE, 0u, WB_LINK_CONNECTED, 80u);
    run_task(0u);
    f = find_cmd(mark, WB_CMD_SET_CHANNEL);
    assert(f != NULL && f->len == 3u && f->payload[2] == 1u);
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 80u);
    run_task(0u);
    for (unsigned i = ev_mark; i < event_count; ++i) {
        if (events[i].id == WB_KBD_EVT_PROFILE_CHANGED) {
            assert(events[i].mode == WB_KBD_MODE_BLE && events[i].profile == 2u);
        }
    }
    wb_kbd_snapshot_t snap;
    wb_kbd_snapshot(&kb, &snap);
    assert(snap.profile == 2u);
    assert(had_event_from(ev_mark, WB_KBD_EVT_PROFILE_CHANGED));

    /* 10. USB 插入：切 USB 模式并产生事件。 */
    mark = event_count;
    usb = true;
    run_task(0u);
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_USB);
    assert(had_event_from(mark, WB_KBD_EVT_USB_PLUGGED));
    assert(had_event_from(mark, WB_KBD_EVT_MODE_CHANGED));

    /* 11. USB 拔出：恢复上次无线模式（槽位键已切到 BLE 槽 2）。 */
    mark = event_count;
    usb = false;
    run_task(0u);
    inject_status(WB_WIRE_MODE_BLE, 1u, WB_LINK_CONNECTED, 80u);
    run_task(0u);
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_BLE);
    assert(had_event_from(mark, WB_KBD_EVT_USB_UNPLUGGED));

    /* 12. 主动休眠（不再先发 OFFLINE）与 USB 插入唤醒。 */
    mark = sent_count;
    assert(!wb_kbd_sleep_now(&kb)); /* 入队 DEEP_SLEEP，等待 ACK */
    run_task(0u);
    assert(find_cmd(mark, WB_CMD_OFFLINE) == NULL);
    assert(wb_kbd_sleep_now(&kb) || wb_kbd_power_state(&kb) == WB_KBD_POWER_SLEEP);
    run_task(0u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_SLEEP);
    assert(find_cmd(mark, WB_CMD_DEEP_SLEEP) != NULL);

    ev_mark = event_count;
    usb = true;
    run_task(0u);
    assert(wb_kbd_power_state(&kb) == WB_KBD_POWER_ACTIVE);
    assert(had_event_from(ev_mark, WB_KBD_EVT_SLEEP_EXIT));

    puts("PASS: wb_kbd init/ready, identity sync, battery events, idle/standby/sleep, "
         "wake key suppress, wake guard, mode/profile keycodes, USB priority/restore, sleep-now/wake");
    hard_power_tests();
    return 0;
}
