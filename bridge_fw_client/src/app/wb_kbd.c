/**
  ******************************************************************************
  * @file    wb_kbd.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-24
  * @brief   三模键盘无线应用库（wb_kbd）实现。
  *          负责运行时板级绑定、状态事件差分、身份配置同步、功耗状态机
  *          （ACTIVE/IDLE/STANDBY/SLEEP）、模式/槽位/配对控制与键码处理。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 QMK 三模键盘无线应用库（bridge_fw_client）。
  * 默认参数与策略位定义见 wb_kbd_config.h。
  *
  ******************************************************************************
  */

#include <string.h>

#include "wb_kbd.h"
#include "wb_keycodes.h"
#include "wb_session.h"
#include "wb_host.h"
#include "wb_transport.h" /* wb_now_ms */

#if defined(__GNUC__)
#    define WB_KBD_WEAK __attribute__((weak))
#else
#    define WB_KBD_WEAK
#endif

/* ------------------------------ 弱钩子与板级绑定 ------------------------------ */

/**
  * @fn      wb_kbd_board_usb_present
  * @brief   弱默认 USB 在位检测：非 QMK 环境默认视为 USB 不在场。
  * @param   None
  * @retval  false
  * @note    QMK 构建由 wb_kbd_qmk.c 提供强实现；也可用 cfg.hooks.usb_present 覆盖。
  */
WB_KBD_WEAK bool wb_kbd_board_usb_present(void) { return false; }

/**
  * @fn      wb_kbd_board_idle_elapsed_ms
  * @brief   弱默认空闲计时：返回不可用标记，由应用库退回内部计时。
  * @param   None
  * @retval  WB_KBD_ACTIVITY_UNAVAILABLE
  * @note    QMK 构建由 wb_kbd_qmk.c 提供强实现；也可用 cfg.hooks.idle_elapsed_ms 覆盖。
  */
WB_KBD_WEAK uint32_t wb_kbd_board_idle_elapsed_ms(void) { return WB_KBD_ACTIVITY_UNAVAILABLE; }

/* 运行时板级绑定：通讯库通过 wb_board_bind 读取这里的配置与回调。 */
static wb_board_config_t s_board_cfg;
static wb_board_ops_t s_board_ops;
static wb_kbd_t *s_active;

/**
  * @fn      kbd_on_state
  * @brief   通讯库状态变化回调（占位，实际状态由周期任务轮询读取）。
  * @param   st: 通讯库状态快照
  * @retval  None
  */
static void kbd_on_state(const wb_state_t *st) {
    (void)st; /* 状态由任务轮询读取，回调仅保留板级扩展点。 */
}

/**
  * @fn      kbd_batt_sample
  * @brief   把通讯库的电量采样请求转发给用户配置的板级回调。
  * @param   mv: 输出电池电压 mV
  * @param   pct: 输出电量百分比
  * @param   charging: 输出充电状态
  * @retval  true: 采样成功；false: 未配置采样或采样失败
  */
static bool kbd_batt_sample(uint16_t *mv, uint8_t *pct, bool *charging) {
    if (!s_active || !s_active->cfg || !s_active->cfg->battery.sample) {
        return false;
    }
    return s_active->cfg->battery.sample(mv, pct, charging);
}

/**
  * @fn      usb_present_now
  * @brief   读取当前 USB 在位状态，优先使用用户钩子，其次使用板级默认实现。
  * @param   k: 应用库句柄
  * @retval  true: USB 在场
  */
static bool usb_present_now(const wb_kbd_t *k) {
    if (k->cfg->hooks.usb_present) {
        return k->cfg->hooks.usb_present();
    }
    return wb_kbd_board_usb_present();
}

/**
  * @fn      kbd_usb_present
  * @brief   交给通讯库的 USB 在位检测。
  * @param   None
  * @retval  true: USB 在场且未禁用 USB 优先策略
  * @note    关闭 USB 优先时对通讯库恒返回 false，避免自动切回 USB。
  */
static bool kbd_usb_present(void) {
    if (!s_active || !s_active->cfg) {
        return false;
    }
    if (s_active->cfg->policy.flags & WB_KBD_POLICY_NO_USB_PRIORITY) {
        return false;
    }
    return usb_present_now(s_active);
}

/**
  * @fn      kbd_on_error
  * @brief   记录通讯库上报的错误码。
  * @param   code: 协议错误码
  * @retval  None
  */
static void kbd_on_error(uint8_t code) {
    if (s_active) {
        s_active->last_error = code;
    }
}

/* ------------------------------ 内部工具 ------------------------------ */

/**
  * @fn      now_ms
  * @brief   读取系统毫秒时基。
  * @param   None
  * @retval  当前毫秒数
  */
static uint32_t now_ms(void) { return wb_now_ms(); }

/**
  * @fn      idle_elapsed_ms
  * @brief   计算距离最近一次输入活动的空闲时间。
  * @param   k: 应用库句柄
  * @retval  空闲毫秒数
  * @note    优先级：cfg.hooks.idle_elapsed_ms → QMK 强钩子 → 库内部计时。
  */
static uint32_t idle_elapsed_ms(const wb_kbd_t *k) {
    if (k->cfg->hooks.idle_elapsed_ms) {
        return k->cfg->hooks.idle_elapsed_ms();
    }
    uint32_t v = wb_kbd_board_idle_elapsed_ms();
    if (v != WB_KBD_ACTIVITY_UNAVAILABLE) {
        return v;
    }
    return now_ms() - k->last_activity_ms;
}

/**
  * @fn      max_profiles
  * @brief   获取生效的 BLE 槽位数量。
  * @param   k: 应用库句柄
  * @retval  1..3 的槽位数，配置非法时使用默认 3
  */
static uint8_t max_profiles(const wb_kbd_t *k) {
    uint8_t n = k->cfg->identity.max_ble_profiles;
    return (n >= 1u && n <= 3u) ? n : WB_KBD_DEFAULT_PROFILES;
}

/* 生效配置直接按“cfg 为 0 回落默认值”从 const 配置读取，省掉句柄里的 7 个冗余字段。 */
static uint32_t cfg_idle_ms(const wb_kbd_t *k) {
    return k->cfg->policy.idle_timeout_ms ? k->cfg->policy.idle_timeout_ms : WB_KBD_DEFAULT_IDLE_MS;
}
static uint32_t cfg_standby_ms(const wb_kbd_t *k) {
    return k->cfg->policy.standby_timeout_ms ? k->cfg->policy.standby_timeout_ms : WB_KBD_DEFAULT_STANDBY_MS;
}
static uint32_t cfg_sleep_ms(const wb_kbd_t *k) {
    return k->cfg->policy.sleep_timeout_ms ? k->cfg->policy.sleep_timeout_ms : WB_KBD_DEFAULT_SLEEP_MS;
}
static uint16_t cfg_wake_guard_ms(const wb_kbd_t *k) {
    return k->cfg->policy.wake_guard_ms ? k->cfg->policy.wake_guard_ms : WB_KBD_DEFAULT_WAKE_GUARD_MS;
}
static uint8_t cfg_low_pct(const wb_kbd_t *k) {
    return k->cfg->battery.low_pct ? k->cfg->battery.low_pct : WB_KBD_DEFAULT_LOW_PCT;
}
static uint8_t cfg_crit_pct(const wb_kbd_t *k) {
    uint8_t crit = k->cfg->battery.crit_pct ? k->cfg->battery.crit_pct : WB_KBD_DEFAULT_CRIT_PCT;
    uint8_t low  = cfg_low_pct(k);
    return crit > low ? low : crit;
}
static uint16_t cfg_batt_period_ms(const wb_kbd_t *k) {
    return k->cfg->battery.sample_period_ms ? k->cfg->battery.sample_period_ms : WB_KBD_DEFAULT_BATT_PERIOD_MS;
}

/**
  * @fn      sync_hw_mode
  * @brief   把“无 USB 时优先的无线模式”同步给通讯库。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    用于 USB 拔出后自动恢复最近一次无线模式（BLE/2.4G）。
  */
static void sync_hw_mode(const wb_kbd_t *k) {
    bool restore = !(k->cfg->policy.flags &
                     (WB_KBD_POLICY_NO_USB_PRIORITY | WB_KBD_POLICY_NO_RESTORE));
    uint8_t mode = (restore && k->last_wireless_mode == (uint8_t)WB_KBD_MODE_2G4)
                       ? WB_MODE_2G4
                       : WB_MODE_BLE;
    wb_set_hw_wireless_mode(mode);
}

/**
  * @fn      map_mode
  * @brief   把通讯库模式值映射为应用库对外模式枚举。
  * @param   mode: 通讯库 WB_MODE_* 模式值
  * @retval  wb_kbd_mode_t 模式
  */
static wb_kbd_mode_t map_mode(uint8_t mode) {
    switch (mode) {
        case WB_MODE_USB:
            return WB_KBD_MODE_USB;
        case WB_MODE_2G4:
        case WB_MODE_2G4_PAIR:
            return WB_KBD_MODE_2G4;
        default:
            return WB_KBD_MODE_BLE;
    }
}

/**
  * @fn      emit_event
  * @brief   向用户事件回调发出事件。
  * @param   k: 应用库句柄
  * @param   id: 事件类型
  * @retval  None
  */
static void emit_event(wb_kbd_t *k, wb_kbd_evt_t id) {
    wb_kbd_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.id = id;
    if (k->cfg->hooks.on_event) {
        k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
    }
}

/**
  * @fn      link_state_of
  * @brief   计算对外呈现的无线链路状态。
  * @param   k: 应用库句柄
  * @retval  无线状态枚举；STANDBY/SLEEP 时归一为 WB_KBD_WL_SLEEP
  */
static wb_kbd_wl_t link_state_of(const wb_kbd_t *k) {
    /* STANDBY 仅表示空闲省电状态，不再主动断开无线链路；仅深睡才归一为 SLEEP。 */
    if (k->power == WB_KBD_POWER_SLEEP) {
        return WB_KBD_WL_SLEEP;
    }
    return (wb_kbd_wl_t)wb_wl();
}

/**
  * @fn      fill_snapshot
  * @brief   汇总通讯库与应用层状态，生成一份完整状态快照。
  * @param   k: 应用库句柄
  * @param   out: 输出快照，调用方分配
  * @retval  None
  */
static void fill_snapshot(const wb_kbd_t *k, wb_kbd_snapshot_t *out) {
    memset(out, 0, sizeof(*out));
    out->mode = map_mode(wb_mode());
    out->wl = link_state_of(k);
    out->power = (wb_kbd_power_state_t)k->power;
    out->profile = k->cfg->hooks.module_power && !wb_kbd_ready(k) ? k->saved_profile : wb_profile();
    if (k->cfg->hooks.module_power && k->module_on && !wb_kbd_ready(k)) {
        out->mode = (wb_kbd_mode_t)k->last_wireless_mode;
    }
    out->linked = (k->power == WB_KBD_POWER_SLEEP) ? false : wb_linked();
    out->usb_present = usb_present_now(k);
    out->charging = wb_batt_charging();
    out->batt_pct = wb_batt_pct();
    out->batt_mv = wb_batt_mv();
    out->batt_low = wb_batt_low();
    out->batt_crit = wb_batt_crit();
    out->led = wb_led();
}

/**
  * @fn      text_valid_len
  * @brief   校验身份字符串是否为合法的可打印 ASCII，并返回长度。
  * @param   s: 待校验字符串
  * @param   max_len: 允许的最大字节数
  * @param   out_len: 输出字符串长度
  * @retval  true: 合法（非空、可见、有界）；false: 非法
  */
static bool text_valid_len(const char *s, uint8_t max_len, uint8_t *out_len) {
    bool visible = false;
    uint16_t i;
    if (!s) {
        return false;
    }
    for (i = 0u; i < max_len; ++i) {
        uint8_t c = (uint8_t)s[i];
        if (c == 0u) {
            break;
        }
        if (c < 0x20u || c > 0x7Eu) {
            return false;
        }
        if (c != (uint8_t)' ') {
            visible = true;
        }
    }
    if (i == 0u || !visible || i > max_len) {
        return false;
    }
    if (i == max_len && s[max_len] != '\0') {
        return false;
    }
    *out_len = (uint8_t)i;
    return true;
}

/* ------------------------------ 事件差分 ------------------------------ */

static void note_activity(wb_kbd_t *k);
static void module_off(wb_kbd_t *k);
static void module_start(wb_kbd_t *k, uint8_t mode);

/**
  * @fn      try_resume_standby
  * @brief   从 STANDBY 恢复链路，下发 OFFLINE(0) 解除模组离线。
  * @param   k: 应用库句柄
  * @retval  true: 无需恢复或已成功入队；false: 队列满，待下次任务重试
  */
static bool try_resume_standby(wb_kbd_t *k) {
    uint8_t p = 0u;
    if (!k->offline_sent) {
        return true;
    }
    if (!wb_request(WB_REQ_OFFLINE, &p, 1u)) {
        return false;
    }
    k->offline_sent = false;
    return true;
}

/**
  * @fn      dispatch_events
  * @brief   对相邻两次状态快照做边沿差分，向用户回调分发事件。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    仅在收到过模组 STATUS 后运行；负责模式/槽位/链路/USB/电量/
  *         充电/失联/协议错误等事件，并同步 USB 拔出后的无线模式偏好。
  */
static void dispatch_events(wb_kbd_t *k) {
    wb_kbd_snapshot_t cur;
    if (!k->have_status) {
        return;
    }
    fill_snapshot(k, &cur);
    if (!k->prev_valid) {
        k->prev = cur;
        k->prev_valid = true;
        if (cur.mode != WB_KBD_MODE_USB) {
            k->last_wireless_mode = (uint8_t)cur.mode;
        }
        return;
    }
    const wb_kbd_snapshot_t *p = &k->prev;
    if (cur.mode != p->mode) {
        wb_kbd_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.id = WB_KBD_EVT_MODE_CHANGED;
        ev.mode = (uint8_t)cur.mode;
        ev.profile = cur.profile;
        if (k->cfg->hooks.on_event) {
            k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
        }
    }
    if (cur.profile != p->profile) {
        wb_kbd_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.id = WB_KBD_EVT_PROFILE_CHANGED;
        ev.mode = (uint8_t)cur.mode;
        ev.profile = cur.profile;
        if (k->cfg->hooks.on_event) {
            k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
        }
    }
    if (cur.linked != p->linked) {
        emit_event(k, cur.linked ? WB_KBD_EVT_LINK_UP : WB_KBD_EVT_LINK_DOWN);
    }
    if (cur.usb_present != p->usb_present) {
        emit_event(k, cur.usb_present ? WB_KBD_EVT_USB_PLUGGED : WB_KBD_EVT_USB_UNPLUGGED);
    }
    if (cur.batt_pct != p->batt_pct || cur.batt_mv != p->batt_mv) {
        wb_kbd_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.id = WB_KBD_EVT_BATTERY_CHANGED;
        ev.battery_pct = cur.batt_pct;
        ev.battery_mv = cur.batt_mv;
        if (k->cfg->hooks.on_event) {
            k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
        }
    }
    if (!p->batt_low && cur.batt_low) {
        emit_event(k, WB_KBD_EVT_BATTERY_LOW);
    }
    if (!p->batt_crit && cur.batt_crit) {
        emit_event(k, WB_KBD_EVT_BATTERY_CRITICAL);
    }
    if (cur.charging != p->charging) {
        wb_kbd_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.id = WB_KBD_EVT_CHARGING_CHANGED;
        ev.charging = cur.charging;
        if (k->cfg->hooks.on_event) {
            k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
        }
    }
    if (cur.mode != p->mode && cur.mode != WB_KBD_MODE_USB) {
        k->last_wireless_mode = (uint8_t)cur.mode;
        sync_hw_mode(k);
    }
    /* 模组通讯失联/恢复 */
    bool lost = wb_comm_lost != 0u;
    if (lost != k->prev_comm_lost) {
        emit_event(k, lost ? WB_KBD_EVT_MODULE_LOST : WB_KBD_EVT_MODULE_RECOVERED);
    }
    /* 协议错误 */
    uint8_t err = wb_tx_error;
    if (err != k->prev_tx_error) {
        if (err) {
            wb_kbd_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.id = WB_KBD_EVT_ERROR;
            ev.error = err;
            if (k->cfg->hooks.on_event) {
                k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
            }
        }
    }
    k->prev_comm_lost = lost;
    k->prev_tx_error = err;
    k->prev = cur;
}

/* ------------------------------ 身份配置同步 ------------------------------ */
/* 每条命令等 ACK 后再发下一条，适配小 TX 队列。 */

/**
  * @fn      identity_configured
  * @brief   判断用户是否配置了任意一项身份信息。
  * @param   c: 应用配置
  * @retval  true: 至少配置了 VID/PID 或某项名称
  */
static bool identity_configured(const wb_kbd_cfg_t *c) {
    const wb_kbd_identity_cfg_t *id = &c->identity;
    return id->usb_vid || id->usb_pid || id->usb_manufacturer || id->usb_product ||
           id->ble_manufacturer || id->ble_product || id->ble_name;
}

/**
  * @fn      sync_needed
  * @brief   判断开机后是否需要进行身份配置同步。
  * @param   k: 应用库句柄
  * @retval  true: 需要同步；false: 已禁用或无需同步
  * @note    即使未配置身份，只要要求关闭 BLE 电量上报也需要一轮同步。
  */
static bool sync_needed(const wb_kbd_t *k) {
    if (k->cfg->policy.flags & WB_KBD_POLICY_NO_IDENTITY_SYNC) {
        return false;
    }
    return identity_configured(k->cfg) ||
           (k->cfg->policy.flags & WB_KBD_POLICY_NO_BLE_BATTERY_REPORT) != 0u;
}

/**
  * @fn      sync_next_command
  * @brief   生成身份同步状态机的下一条命令。
  * @param   k: 应用库句柄
  * @param   payload: 输出命令载荷缓冲
  * @param   len: 输出载荷长度
  * @retval  下一条要发送的逻辑请求；WB_REQ_COUNT 表示全部步骤已完成
  * @note    未配置的步骤会被自动跳过。
  */
static wb_req_t sync_next_request(wb_kbd_t *k, uint8_t *payload, uint8_t *len) {
    const wb_kbd_identity_cfg_t *id = &k->cfg->identity;
    uint8_t n;
    while (true) {
        switch (k->sync_step) {
            case 0:
                /* BLE 电量上报开关：模组 RAM 状态，每次同步重新下发。 */
                payload[0] = (k->cfg->policy.flags & WB_KBD_POLICY_NO_BLE_BATTERY_REPORT) ? 0u : 1u;
                *len = 1u;
                return WB_REQ_BLE_BATTERY_REPORT;
            case 1:
                if (id->usb_vid && id->usb_pid) {
                    payload[0] = (uint8_t)(id->usb_vid & 0xFFu);
                    payload[1] = (uint8_t)(id->usb_vid >> 8);
                    payload[2] = (uint8_t)(id->usb_pid & 0xFFu);
                    payload[3] = (uint8_t)(id->usb_pid >> 8);
                    *len = 4u;
                    return WB_REQ_SET_USB_IDS;
                }
                break;
            case 2:
                if (text_valid_len(id->usb_manufacturer, WB_KBD_USB_TEXT_MAX, &n)) {
                    memcpy(payload, id->usb_manufacturer, n);
                    *len = n;
                    return WB_REQ_SET_USB_MANUFACTURER;
                }
                break;
            case 3:
                if (text_valid_len(id->usb_product, WB_KBD_USB_TEXT_MAX, &n)) {
                    memcpy(payload, id->usb_product, n);
                    *len = n;
                    return WB_REQ_SET_USB_NAME;
                }
                break;
            case 4:
                if (text_valid_len(id->ble_manufacturer, WB_KBD_BLE_TEXT_MAX, &n)) {
                    memcpy(payload, id->ble_manufacturer, n);
                    *len = n;
                    return WB_REQ_SET_BLE_MANUFACTURER;
                }
                break;
            case 5:
                if (text_valid_len(id->ble_product, WB_KBD_BLE_TEXT_MAX, &n)) {
                    memcpy(payload, id->ble_product, n);
                    *len = n;
                    return WB_REQ_SET_BLE_PRODUCT;
                }
                break;
            case 6:
                if (text_valid_len(id->ble_name, WB_KBD_BLE_NAME_MAX, &n)) {
                    memcpy(payload, id->ble_name, n);
                    *len = n;
                    return WB_REQ_SET_BLE_NAME;
                }
                break;
            default:
                return WB_REQ_COUNT;
        }
        k->sync_step++;
    }
}

/**
  * @fn      sync_task
  * @brief   推进身份配置同步状态机。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    仅在 ACTIVE 且收到 STATUS 后运行；每条命令等队列空闲后下发；
  *         遇到协议错误或超时则结束本轮同步并上报 ERROR 事件。
  */
static void sync_task(wb_kbd_t *k) {
    uint32_t now = now_ms();
    if (k->sync_done && !k->sync_active) {
        return;
    }
    if (!k->have_status || k->power != WB_KBD_POWER_ACTIVE) {
        return;
    }
    if (!k->sync_active) {
        if (k->sync_retry_ms && (int32_t)(now - k->sync_retry_ms) < 0) {
            return; /* 失败后的重试冷却窗口 */
        }
        k->sync_retry_ms = 0u;
        k->sync_active = true;
        k->sync_step = 0u;
        k->sync_ms = now;
    }
    if (wb_tx_error || wb_tx_blocked) {
        /* 一次瞬时/永久拒绝不应让身份同步永久放弃：冷却后从第 0 步重试。 */
        k->sync_active = false;
        k->sync_done = false;
        k->sync_retry_ms = now + 2000u;
        if (wb_tx_error) {
            wb_kbd_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.id = WB_KBD_EVT_ERROR;
            ev.error = wb_tx_error;
            if (k->cfg->hooks.on_event) {
                k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
            }
        }
        return;
    }
    if (!wb_tx_idle()) {
        if ((uint32_t)(now - k->sync_ms) > WB_KBD_SYNC_TIMEOUT_MS) {
            k->sync_active = false;
            k->sync_done = true;
        }
        return;
    }
    uint8_t payload[WB_KBD_BLE_TEXT_MAX];
    uint8_t len = 0u;
    wb_req_t req = sync_next_request(k, payload, &len);
    if (req >= WB_REQ_COUNT) {
        k->sync_active = false;
        k->sync_done = true;
        return;
    }
    if (!wb_request(req, payload, len)) {
        return; /* 队列暂满，下一拍重试同一步 */
    }
    k->sync_step++;
    k->sync_ms = now;
}

/* ------------------------------ 功耗状态机 ------------------------------ */

/**
  * @fn      enter_standby
  * @brief   进入 STANDBY：向模组下发 OFFLINE(1) 软离线命令。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    若此前已发送过离线则不重复发送。
  */
static void enter_standby(wb_kbd_t *k) {
    /* STANDBY 只表示空闲省电（灯灭），不向模组下发 OFFLINE 断链：
     * 避免离开 5 分钟后首键需要重新广播/回连而出现无响应。
     * 真正的省电由模组协议栈睡眠与 30 分钟后的 SLEEP（硬断电）承担。 */
    (void)k;
}

/**
  * @fn      enter_sleep
  * @brief   请求并进入 SLEEP：下发 DEEP_SLEEP(0x51)，等 ACK 与队列排空后停机。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    两阶段推进：先入队 DEEP_SLEEP，再等队列空闲确认 ACK 后置 SLEEP
  *         并调用 mcu_sleep 钩子；失败时做 30s 冷却并上报 ERROR。USB 在场拒绝深睡。
  */
static void enter_sleep(wb_kbd_t *k) {
    uint32_t now = now_ms();
    if (k->power == WB_KBD_POWER_SLEEP) {
        return;
    }
    if (usb_present_now(k)) {
        return; /* 固件在 USB 模式拒绝深睡，策略也保持一致 */
    }
    if (k->cfg->hooks.module_power) {
        module_off(k);
    } else {
        if (k->sleep_req_state == 0u) {
            if ((int32_t)(now - k->sleep_retry_at) < 0) {
                return; /* 上次失败后的冷却期 */
            }
            if (!wb_tx_idle()) {
                return;
            }
            if (!wb_request(WB_REQ_DEEP_SLEEP, NULL, 0u)) {
                return;
            }
            k->sleep_req_state = 1u;
            k->sleep_req_ms = now;
            return;
        }
        /* 等待 DEEP_SLEEP 的 ACK 与队列排空 */
        if (wb_tx_error || wb_tx_blocked) {
            k->sleep_req_state = 0u;
            k->sleep_retry_at = now + WB_KBD_SLEEP_RETRY_MS;
            wb_kbd_event_t ev;
            memset(&ev, 0, sizeof(ev));
            ev.id = WB_KBD_EVT_ERROR;
            ev.error = wb_tx_error;
            if (k->cfg->hooks.on_event) {
                k->cfg->hooks.on_event(k->cfg->hooks.ctx, k, &ev);
            }
            return;
        }
        if (!wb_tx_idle()) {
            /* 不取消已入队的深睡命令，避免稍后误睡；超时后保持 STANDBY 继续等。 */
            if ((uint32_t)(now - k->sleep_req_ms) > WB_KBD_SLEEP_ACK_TIMEOUT_MS &&
                k->power != WB_KBD_POWER_STANDBY) {
                k->power = WB_KBD_POWER_STANDBY;
            }
            return;
        }
    }
    /* ACK 完成且队列空闲：进入深睡。 */
    k->sleep_req_state = 0u;
    k->power = WB_KBD_POWER_SLEEP;
    k->last_sleep_sample_ms = now;
    if (k->prev.linked) {
        k->prev.linked = false;
        emit_event(k, WB_KBD_EVT_LINK_DOWN);
    }
    fill_snapshot(k, &k->prev);
    emit_event(k, WB_KBD_EVT_SLEEP_ENTER);
    if (k->cfg->hooks.mcu_sleep) {
        k->cfg->hooks.mcu_sleep();
    }
}

/**
  * @fn      power_task
  * @brief   功耗状态机：按空闲时间与策略推进 ACTIVE→IDLE→STANDBY→SLEEP。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    禁用休眠或 USB 在场时保持 ACTIVE；唤醒防抖窗口内不重新计时入睡。
  */
static void power_task(wb_kbd_t *k) {
    uint32_t now = now_ms();
    if (k->cfg->policy.flags & WB_KBD_POLICY_NO_SLEEP) {
        k->power = WB_KBD_POWER_ACTIVE;
        return;
    }
    if (usb_present_now(k)) {
        /* USB 在场：保持唤醒；若在 STANDBY 则恢复链路。 */
        if (k->power != WB_KBD_POWER_ACTIVE) {
            k->power = WB_KBD_POWER_ACTIVE;
            (void)try_resume_standby(k);
            k->last_activity_ms = now;
        }
        return;
    }
    if ((uint32_t)(now - k->wake_ms) < cfg_wake_guard_ms(k)) {
        return; /* 唤醒防抖窗口内不重新计时入睡 */
    }
    uint32_t idle = idle_elapsed_ms(k);
    if (k->force_idle || k->suspended) {
        idle = WB_KBD_ACTIVITY_UNAVAILABLE;
    }
    if (k->power == WB_KBD_POWER_ACTIVE) {
        if (idle >= cfg_idle_ms(k)) {
            k->power = WB_KBD_POWER_IDLE;
        }
    }
    if (k->power == WB_KBD_POWER_IDLE) {
        if (idle >= cfg_standby_ms(k)) {
            enter_standby(k);
            k->power = WB_KBD_POWER_STANDBY;
        }
    }
    if (k->power == WB_KBD_POWER_STANDBY) {
        if (idle >= cfg_sleep_ms(k)) {
            enter_sleep(k);
        }
    }
}

/**
  * @fn      sleep_poll
  * @brief   深睡态下轮询唤醒源（按键由 process_record / wakeup 触发）。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    周期检查 USB 插入与充电状态；受 NO_WAKE_ON_USB/NO_WAKE_ON_CHARGE
  *         策略位控制。深睡期间不调用 wb_task()，避免唤醒模组 UART。
  */
static void sleep_poll(wb_kbd_t *k) {
    uint32_t now = now_ms();
    if (!(k->cfg->policy.flags & WB_KBD_POLICY_NO_WAKE_ON_USB) && usb_present_now(k)) {
        (void)wb_kbd_wake(k);
        return;
    }
    if (!(k->cfg->policy.flags & WB_KBD_POLICY_NO_WAKE_ON_CHARGE) && k->cfg->battery.sample) {
        if ((uint32_t)(now - k->last_sleep_sample_ms) >= (uint32_t)cfg_batt_period_ms(k)) {
            uint16_t mv = 0u;
            uint8_t pct = 0u;
            bool charging = false;
            k->last_sleep_sample_ms = now;
            if (k->cfg->battery.sample(&mv, &pct, &charging) && charging) {
                (void)wb_kbd_wake(k);
            }
        }
    }
}

/**
  * @fn      note_activity
  * @brief   记录一次输入活动，重置空闲计时并退出 IDLE/STANDBY。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    深睡状态下仅刷新计时，实际唤醒由 wb_kbd_wake() 完成。
  */
static void note_activity(wb_kbd_t *k) {
    k->last_activity_ms = now_ms();
    k->force_idle = false;
    if (k->power == WB_KBD_POWER_SLEEP) {
        return;
    }
    if (k->power != WB_KBD_POWER_ACTIVE) {
        k->power = WB_KBD_POWER_ACTIVE;
        if (k->offline_sent) {
            (void)try_resume_standby(k);
        }
    }
}

/* ------------------------------ 启动与键码 ------------------------------ */

/**
  * @fn      fill_board_cfg
  * @brief   把应用库配置转换为通讯库所需的板级配置与回调表。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    未接引脚归一化为 PAL_NOLINE；串口号/槽位等 0 值回落默认。
  */
static void fill_board_cfg(const wb_kbd_t *k) {
    const wb_kbd_cfg_t *c = k->cfg;
    memset(&s_board_cfg, 0, sizeof(s_board_cfg));
    s_board_cfg.tx_line = c->link.tx_line;
    s_board_cfg.rx_line = c->link.rx_line;
    s_board_cfg.mode_line = c->link.mode_line ? c->link.mode_line : PAL_NOLINE;
    s_board_cfg.pair_line = c->link.pair_line ? c->link.pair_line : PAL_NOLINE;
    s_board_cfg.nreset_line = c->link.nreset_line ? c->link.nreset_line : PAL_NOLINE;
    s_board_cfg.uart_pal_mode = c->link.uart_pal_mode;
    s_board_cfg.baud = c->link.baud ? c->link.baud : WB_KBD_DEFAULT_BAUD;
    s_board_cfg.usb_vid = c->identity.usb_vid;
    s_board_cfg.usb_pid = c->identity.usb_pid;
    s_board_cfg.max_ble_profile = max_profiles(k);
    s_board_cfg.batt_low_pct = cfg_low_pct(k);
    s_board_cfg.batt_crit_pct = cfg_crit_pct(k);

    memset(&s_board_ops, 0, sizeof(s_board_ops));
    s_board_ops.on_state = kbd_on_state;
    s_board_ops.on_error = kbd_on_error;
    s_board_ops.usb_present = kbd_usb_present;
    s_board_ops.batt_sample = c->battery.sample ? kbd_batt_sample : NULL;
}

/**
  * @fn      start_kbd
  * @brief   首次任务启动：初始化通讯库并确定是否需要身份同步。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    推迟到首次 wb_kbd_task() 才调用 wb_init()，适配 QMK 安装 USB
  *          驱动的时序。
  */
static void module_off(wb_kbd_t *k) {
    k->restart_pending = false;
    wb_session_power_off();
    k->cfg->hooks.module_power(false);
    k->module_on = k->module_starting = false;
    k->have_status = k->sync_active = k->offline_sent = false;
    k->ready_emitted = false;
    k->sync_done = !sync_needed(k);
    k->sync_retry_ms = 0u;
    k->sync_step = k->sleep_req_state = 0u;
    k->pending_profile = 0u;
}

static void module_start(wb_kbd_t *k, uint8_t mode) {
    k->restart_pending = false;
    k->start_mode = mode;
    if (k->module_on) { return; }
    wb_host_begin_startup();
    k->cfg->hooks.module_power(true);
    k->module_on = k->module_starting = true;
    k->module_on_ms = now_ms();
    k->have_status = k->sync_active = false;
    k->ready_emitted = false;
    k->sync_done = !sync_needed(k);
    k->sync_retry_ms = 0u;
    k->sync_step = 0u;
}

bool wb_kbd_restore(wb_kbd_t *k, wb_kbd_mode_t mode, uint8_t profile) {
    if (!k || !k->cfg || k->started ||
        (mode != WB_KBD_MODE_BLE && mode != WB_KBD_MODE_2G4) ||
        profile < 1u || profile > max_profiles(k)) { return false; }
    k->last_wireless_mode = (uint8_t)mode;
    k->saved_profile = profile;
    sync_hw_mode(k);
    return true;
}

bool wb_kbd_restart_module(wb_kbd_t *k) {
    if (!k || !k->cfg || !k->started || !k->cfg->hooks.module_power) { return false; }
    module_off(k);
    k->restart_pending = true;
    k->restart_off_ms = now_ms();
    return true;
}

bool wb_kbd_ready(const wb_kbd_t *k) {
    return k && k->started && !k->module_starting && wb_has_status() && wb_tx_idle();
}

static void start_kbd(wb_kbd_t *k) {
    k->started = true;
    k->last_activity_ms = now_ms();
    k->sync_done = !sync_needed(k);
    if (k->cfg->hooks.module_power) {
        k->usb_last = usb_present_now(k);
        module_off(k);
        if (!kbd_usb_present()) {
            module_start(k, k->last_wireless_mode == WB_KBD_MODE_2G4 ? WB_MODE_2G4 : WB_MODE_BLE);
        }
    } else {
        wb_init();
    }
}

/**
  * @fn      wb_kbd_init
  * @brief   初始化应用库并绑定运行时板级配置。
  * @param   k: 应用库句柄，由用户静态分配
  * @param   cfg: 应用配置，生命周期需覆盖运行期
  * @retval  true: 初始化成功；false: 参数非法
  */
bool wb_kbd_init(wb_kbd_t *k, const wb_kbd_cfg_t *cfg) {
    if (!k || !cfg) {
        return false;
    }
    memset(k, 0, sizeof(*k));
    k->cfg = cfg;
    k->power = WB_KBD_POWER_ACTIVE;
    k->saved_profile = 1u;
    k->pending_ctrl_req = WB_REQ_COUNT;
    k->last_wireless_mode = (uint8_t)WB_KBD_MODE_BLE;
    k->last_activity_ms = now_ms();
    k->wake_ms = k->last_activity_ms - cfg_wake_guard_ms(k);

    fill_board_cfg(k);
    s_active = k;
    wb_board_bind(&s_board_cfg, &s_board_ops);
    /* 功耗由应用层统一管理：关闭通讯库内部空闲 OFFLINE。 */
    wb_set_idle_offline_ms(0u);
    sync_hw_mode(k);
    return true;
}

/* ------------------------------ 模式 / 槽位 / 配对方法 ------------------------------ */

/**
  * @fn      wb_kbd_mode_set
  * @brief   请求切换到指定三模模式。
  * @param   k: 应用库句柄
  * @param   mode: 目标模式
  * @retval  None
  * @note    睡眠中会先唤醒；无线模式会记录为 USB 拔出后的恢复目标。
  */
void wb_kbd_mode_set(wb_kbd_t *k, wb_kbd_mode_t mode) {
    uint8_t wire;
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    switch (mode) {
        case WB_KBD_MODE_USB:
            wire = WB_MODE_USB;
            k->pending_profile = 0u;
            break;
        case WB_KBD_MODE_2G4:
            wire = WB_MODE_2G4;
            k->last_wireless_mode = (uint8_t)WB_KBD_MODE_2G4;
            k->pending_profile = 0u;
            break;
        case WB_KBD_MODE_BLE:
        default:
            wire = WB_MODE_BLE;
            k->last_wireless_mode = (uint8_t)WB_KBD_MODE_BLE;
            break;
    }
    if (mode != WB_KBD_MODE_USB) {
        sync_hw_mode(k);
    }
    if (k->cfg->hooks.module_power) {
        k->usb_last = usb_present_now(k);
        if (mode == WB_KBD_MODE_USB) { module_off(k); return; }
        module_start(k, wire);
        if (k->module_starting) { return; }
    }
    wb_mode_request(wire);
}

/**
  * @fn      wb_kbd_mode_get
  * @brief   读取当前生效模式。
  * @param   k: 应用库句柄
  * @retval  当前三模模式
  */
wb_kbd_mode_t wb_kbd_mode_get(const wb_kbd_t *k) {
    (void)k;
    return map_mode(wb_mode());
}

/**
  * @fn      wb_kbd_mode_next
  * @brief   按 USB → BLE → 2.4G → USB 顺序切换模式。
  * @param   k: 应用库句柄
  * @retval  None
  */
void wb_kbd_mode_next(wb_kbd_t *k) {
    wb_kbd_mode_t m;
    if (!k || !k->cfg) {
        return;
    }
    m = wb_kbd_mode_get(k);
    if (m == WB_KBD_MODE_USB) {
        wb_kbd_mode_set(k, WB_KBD_MODE_BLE);
    } else if (m == WB_KBD_MODE_BLE) {
        wb_kbd_mode_set(k, WB_KBD_MODE_2G4);
    } else {
        /* 没有 USB 主机时切到“USB 模式”会让键盘输出到不存在的有线主机，
         * 因此在无线模式之间循环，漏掉 USB 档。 */
        wb_kbd_mode_set(k, usb_present_now(k) ? WB_KBD_MODE_USB : WB_KBD_MODE_BLE);
    }
}

/**
  * @fn      wb_kbd_profile_set
  * @brief   切换到指定 BLE 槽位。
  * @param   k: 应用库句柄
  * @param   slot: 槽位号 1..max_ble_profiles，越界直接忽略
  * @retval  None
  */
void wb_kbd_profile_set(wb_kbd_t *k, uint8_t slot) {
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (slot < 1u || slot > max_profiles(k)) {
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    k->saved_profile = slot;
    if (k->cfg->hooks.module_power && (!k->module_on || k->module_starting)) { return; }
    if (wb_mode() != WB_MODE_BLE || wb_mode_switching()) {
        /* 当前不在 BLE 或切换在途：先切到 BLE，待模式确认后再下发 SET_CHANNEL。
         * 不能在这里直接 wb_profile_request()：它会清掉尚未确认的 SET_MODE，
         * 留下 s_mode_pending 永久卡住会话。 */
        k->pending_profile = slot;
        wb_kbd_mode_set(k, WB_KBD_MODE_BLE);
        return;
    }
    k->pending_profile = 0u;
    wb_profile_request(slot);
}

/**
  * @fn      wb_kbd_profile_next
  * @brief   切换到下一个 BLE 槽位（循环）。
  * @param   k: 应用库句柄
  * @retval  None
  */
void wb_kbd_profile_next(wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return;
    }
    uint8_t p = k->cfg->hooks.module_power && !wb_kbd_ready(k) ? k->saved_profile : wb_profile();
    uint8_t max = max_profiles(k);
    wb_kbd_profile_set(k, p >= max ? 1u : (uint8_t)(p + 1u));
}

/**
  * @fn      wb_kbd_profile_prev
  * @brief   切换到上一个 BLE 槽位（循环）。
  * @param   k: 应用库句柄
  * @retval  None
  */
void wb_kbd_profile_prev(wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return;
    }
    uint8_t p = k->cfg->hooks.module_power && !wb_kbd_ready(k) ? k->saved_profile : wb_profile();
    uint8_t max = max_profiles(k);
    wb_kbd_profile_set(k, p <= 1u ? max : (uint8_t)(p - 1u));
}

/**
  * @fn      wb_kbd_pair
  * @brief   发起配对。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    USB 模式下按最近无线模式进入 BLE/2.4G 配对；无线模式下按当前模式配对。
  */
void wb_kbd_pair(wb_kbd_t *k) {
    uint8_t wire;
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (usb_present_now(k)) {
        /* USB 在位时不切走有线主机驱动；配对需在无线模式下进行。 */
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    wb_kbd_mode_t base = wb_kbd_mode_get(k);
    if (base == WB_KBD_MODE_USB) {
        base = (wb_kbd_mode_t)k->last_wireless_mode;
    }
    if (base == WB_KBD_MODE_2G4) {
        wire = WB_MODE_2G4_PAIR;
        k->last_wireless_mode = (uint8_t)WB_KBD_MODE_2G4;
    } else {
        wire = WB_MODE_BLE_PAIR;
        k->last_wireless_mode = (uint8_t)WB_KBD_MODE_BLE;
    }
    sync_hw_mode(k);
    if (k->cfg->hooks.module_power) {
        k->usb_last = usb_present_now(k);
        module_start(k, wire);
        if (k->module_starting) { return; }
    }
    wb_mode_request(wire);
}

/**
  * @fn      wb_kbd_unpair
  * @brief   清除当前无线绑定信息。
  * @param   k: 应用库句柄
  * @retval  None
  */
static bool request_control(wb_kbd_t *k, wb_req_t req, const uint8_t *arg, uint8_t arglen) {
    if (k->cfg->hooks.module_power && (!k->module_on || k->module_starting || !wb_kbd_ready(k))) {
        /* 模组断电/启动窗口内直接 wb_request() 会被 s_power_off 拒绝；
         * 暂存到就绪后由 wb_kbd_task() 补发。 */
        k->pending_ctrl_req = (uint8_t)req;
        k->pending_ctrl_arg = (arglen && arg) ? arg[0] : 0u;
        return false;
    }
    return wb_request(req, arg, arglen);
}

void wb_kbd_unpair(wb_kbd_t *k) {
    uint8_t arg;
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    if (wb_mode() == WB_MODE_BLE) {
        uint8_t p = wb_profile();
        arg = (uint8_t)((p >= 1u && p <= max_profiles(k)) ? (p - 1u) : 0u);
    } else if (wb_mode() == WB_MODE_2G4) {
        arg = 0xFEu; /* 仅清除 Dongle 绑定记录 */
    } else {
        arg = 0xFFu;
    }
    (void)request_control(k, WB_REQ_CLEAR_BOND, &arg, 1u);
}

/**
  * @fn      wb_kbd_unpair_all
  * @brief   清除全部绑定信息（BLE 三槽 + Dongle）。
  * @param   k: 应用库句柄
  * @retval  None
  */
void wb_kbd_unpair_all(wb_kbd_t *k) {
    uint8_t arg = 0xFFu;
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    (void)request_control(k, WB_REQ_CLEAR_BOND, &arg, 1u);
}

/**
  * @fn      wb_kbd_reset_module
  * @brief   软复位模组。
  * @param   k: 应用库句柄
  * @retval  None
  */
void wb_kbd_reset_module(wb_kbd_t *k) {
    if (!k || !k->cfg || !k->started) {
        return;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    (void)request_control(k, WB_REQ_RESET, NULL, 0u);
}

/* ------------------------------ 状态查询 ------------------------------ */

/**
  * @fn      wb_kbd_linked
  * @brief   查询无线链路是否已连接。
  * @param   k: 应用库句柄
  * @retval  true: 已连接；false: 未连接或处于 STANDBY/SLEEP
  */
bool wb_kbd_linked(const wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return false;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        return false;
    }
    return wb_linked();
}

/**
  * @fn      wb_kbd_link_state
  * @brief   查询无线链路状态枚举。
  * @param   k: 应用库句柄
  * @retval  无线状态；STANDBY/SLEEP 归一为 WB_KBD_WL_SLEEP
  */
wb_kbd_wl_t wb_kbd_link_state(const wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return WB_KBD_WL_UNKNOWN;
    }
    return link_state_of(k);
}

/**
  * @fn      wb_kbd_power_state
  * @brief   查询当前应用层功耗状态。
  * @param   k: 应用库句柄
  * @retval  功耗状态枚举
  */
wb_kbd_power_state_t wb_kbd_power_state(const wb_kbd_t *k) {
    if (!k) {
        return WB_KBD_POWER_ACTIVE;
    }
    return (wb_kbd_power_state_t)k->power;
}

/**
  * @fn      wb_kbd_charging
  * @brief   查询电池是否正在充电。
  * @param   k: 应用库句柄
  * @retval  true: 充电中
  */
bool wb_kbd_charging(const wb_kbd_t *k) {
    (void)k;
    return wb_batt_charging();
}

/**
  * @fn      wb_kbd_batt_pct
  * @brief   查询电量百分比。
  * @param   k: 应用库句柄
  * @retval  0..100 的百分比；未知时为 0
  */
uint8_t wb_kbd_batt_pct(const wb_kbd_t *k) {
    (void)k;
    return wb_batt_pct();
}

/**
  * @fn      wb_kbd_batt_mv
  * @brief   查询电池电压。
  * @param   k: 应用库句柄
  * @retval  电压 mV；未知时为 0
  */
uint16_t wb_kbd_batt_mv(const wb_kbd_t *k) {
    (void)k;
    return wb_batt_mv();
}

/**
  * @fn      wb_kbd_batt_low
  * @brief   查询是否处于低电量。
  * @param   k: 应用库句柄
  * @retval  true: 电量低于低电量阈值且未到严重低电量
  */
bool wb_kbd_batt_low(const wb_kbd_t *k) {
    (void)k;
    return wb_batt_low();
}

/**
  * @fn      wb_kbd_batt_crit
  * @brief   查询是否处于严重低电量。
  * @param   k: 应用库句柄
  * @retval  true: 电量低于严重低电量阈值
  */
bool wb_kbd_batt_crit(const wb_kbd_t *k) {
    (void)k;
    return wb_batt_crit();
}

/**
  * @fn      wb_kbd_led
  * @brief   查询键盘 LED 状态位图。
  * @param   k: 应用库句柄
  * @retval  LED 位图
  */
uint8_t wb_kbd_led(const wb_kbd_t *k) {
    (void)k;
    return wb_led();
}

/**
  * @fn      wb_kbd_snapshot
  * @brief   一次性读取完整状态快照。
  * @param   k: 应用库句柄
  * @param   out: 输出快照，调用方分配
  * @retval  None
  */
void wb_kbd_snapshot(const wb_kbd_t *k, wb_kbd_snapshot_t *out) {
    if (!k || !out) {
        return;
    }
    fill_snapshot(k, out);
}

/**
  * @fn      wb_kbd_apply_identity
  * @brief   立即重新下发 cfg.identity 中的身份配置。
  * @param   k: 应用库句柄
  * @retval  true: 已受理并开始同步；false: 参数非法或尚未启动
  * @note    重置同步状态机，由后续任务逐条下发。
  */
bool wb_kbd_apply_identity(wb_kbd_t *k) {
    if (!k || !k->cfg || !k->started) {
        return false;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
    k->sync_step = 0u;
    k->sync_active = false;
    k->sync_done = false;
    k->sync_ms = now_ms();
    return true;
}

/* ------------------------------ 功耗控制 ------------------------------ */

/**
  * @fn      wb_kbd_activity
  * @brief   通知一次外部活动（按键/指针等）。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    重置空闲计时并退出 IDLE/STANDBY；QMK 下 wb_kbd_process_record
  *         已自动调用，一般无需手动调用。
  */
void wb_kbd_activity(wb_kbd_t *k) {
    if (!k || !k->cfg || !k->started) {
        return;
    }
    note_activity(k);
}

/**
  * @fn      wb_kbd_wake
  * @brief   从深睡唤醒。
  * @param   k: 应用库句柄
  * @retval  true: 本次确实由 SLEEP 唤醒；false: 非睡眠状态，仅刷新活动计时
  * @note    唤醒时调用 mcu_wake 钩子，必要时下发 OFFLINE(0)，并至少发送一帧
  *         GET_STATUS 作为模组 UART RX 唤醒脉冲。
  */
bool wb_kbd_wake(wb_kbd_t *k) {
    uint32_t now;
    uint8_t off = 0u;
    if (!k || !k->cfg) {
        return false;
    }
    if (k->power != WB_KBD_POWER_SLEEP) {
        note_activity(k);
        return false;
    }
    now = now_ms();
    k->power = WB_KBD_POWER_ACTIVE;
    k->sleep_req_state = 0u;
    k->sleep_retry_at = 0u;
    k->last_activity_ms = now;
    k->wake_ms = now;
    k->force_idle = false;
    k->suspended = false;
    if (k->cfg->hooks.mcu_wake) {
        k->cfg->hooks.mcu_wake();
    }
    if (k->cfg->hooks.module_power) {
        k->usb_last = usb_present_now(k);
        if (!kbd_usb_present()) {
            module_start(k, k->last_wireless_mode == WB_KBD_MODE_2G4 ? WB_MODE_2G4 : WB_MODE_BLE);
        }
        emit_event(k, WB_KBD_EVT_SLEEP_EXIT);
        return true;
    }
    if (k->offline_sent && wb_request(WB_REQ_OFFLINE, &off, 1u)) {
        k->offline_sent = false;
    }
    /* 至少发一帧到 UART 作为唤醒脉冲，并立即获取模组状态。 */
    (void)wb_request(WB_REQ_GET_STATUS, NULL, 0u);
    emit_event(k, WB_KBD_EVT_SLEEP_EXIT);
    return true;
}

/**
  * @fn      wb_kbd_sleep_now
  * @brief   立即请求休眠。
  * @param   k: 应用库句柄
  * @retval  true: 已进入 SLEEP；false: 尚未满足条件（后续任务继续推进）
  * @note    禁用休眠或 USB 在场时直接返回 false；首次调用通常先入 STANDBY，
  *         再由周期任务完成 DEEP_SLEEP。
  */
bool wb_kbd_sleep_now(wb_kbd_t *k) {
    if (!k || !k->cfg || !k->started) {
        return false;
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        return true;
    }
    if (k->cfg->policy.flags & WB_KBD_POLICY_NO_SLEEP) {
        return false;
    }
    if (usb_present_now(k)) {
        return false;
    }
    k->force_idle = true;
    k->wake_ms = 0u;
    if (k->cfg->hooks.module_power) {
        enter_sleep(k);
        return k->power == WB_KBD_POWER_SLEEP;
    }
    if (k->power != WB_KBD_POWER_STANDBY) {
        k->power = WB_KBD_POWER_STANDBY;
    }
    enter_sleep(k);
    return k->power == WB_KBD_POWER_SLEEP;
}

/**
  * @fn      wb_kbd_suspend
  * @brief   标记系统进入挂起，加速进入空闲/休眠。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    可接到 QMK suspend_power_down_kb()。
  */
void wb_kbd_suspend(wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return;
    }
    k->suspended = true;
}

/**
  * @fn      wb_kbd_wakeup
  * @brief   标记系统退出挂起，并按需从深睡唤醒。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    可接到 QMK suspend_wakeup_init_kb()。
  */
void wb_kbd_wakeup(wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return;
    }
    k->suspended = false;
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
    } else {
        note_activity(k);
    }
}

/* ------------------------------ 周期任务与键码处理 ------------------------------ */

/**
  * @fn      wb_kbd_task
  * @brief   应用库周期任务。
  * @param   k: 应用库句柄
  * @retval  None
  * @note    首次调用启动通讯库；SLEEP 状态下只轮询唤醒源，不调用 wb_task()
  *         以避免 UART 唤醒模组；其余状态依次完成收发、事件分发、身份同步
  *         与功耗状态机。
  */
void wb_kbd_task(wb_kbd_t *k) {
    if (!k || !k->cfg) {
        return;
    }
    if (!k->started) {
        start_kbd(k);
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        sleep_poll(k);
        return;
    }
    if (k->cfg->hooks.module_power) {
        bool usb = usb_present_now(k);
        if (usb != k->usb_last) {
            k->usb_last = usb;
            k->restart_pending = false;
            if (!(k->cfg->policy.flags & WB_KBD_POLICY_NO_USB_PRIORITY)) {
                if (usb) { module_off(k); }
                else {
                    uint32_t now = now_ms();
                    /* 刚拔线/刚回落无线：刷新活动时间，避免沿用插着 USB 时的旧空闲时长
                     * 立即触发 STANDBY 甚至直接 enter_sleep()。 */
                    k->last_activity_ms = now;
                    k->wake_ms = now;
                    module_start(k, k->last_wireless_mode == WB_KBD_MODE_2G4 ? WB_MODE_2G4 : WB_MODE_BLE);
                }
            }
        }
        if (k->restart_pending && (uint32_t)(now_ms() - k->restart_off_ms) >= 20u) {
            module_start(k, k->last_wireless_mode == WB_KBD_MODE_2G4 ? WB_MODE_2G4 : WB_MODE_BLE);
        }
        if (k->module_starting && (uint32_t)(now_ms() - k->module_on_ms) >= 100u) {
            wb_session_power_on(k->start_mode, k->saved_profile);
            k->module_starting = false;
        }
    }
    if (k->offline_sent && k->power == WB_KBD_POWER_ACTIVE) {
        (void)try_resume_standby(k);
    }

    wb_task();
    if (!k->have_status && wb_has_status()) {
        k->have_status = true;
    }

    if (k->have_status && !k->ready_emitted) {
        k->ready_emitted = true;
        emit_event(k, WB_KBD_EVT_READY);
    }
    if ((!k->cfg->hooks.module_power || wb_kbd_ready(k))) {
        if (k->pending_ctrl_req < WB_REQ_COUNT && (!k->cfg->hooks.module_power || k->module_on)) {
            uint8_t req = k->pending_ctrl_req;
            uint8_t arg = k->pending_ctrl_arg;
            k->pending_ctrl_req = WB_REQ_COUNT;
            if (req == WB_REQ_CLEAR_BOND) {
                (void)wb_request((wb_req_t)req, &arg, 1u);
            } else {
                (void)wb_request((wb_req_t)req, NULL, 0u);
            }
        }
        if (k->pending_profile && (!k->cfg->hooks.module_power || k->module_on) &&
            !k->module_starting &&
            wb_mode() == WB_MODE_BLE && !wb_mode_switching() && wb_tx_idle()) {
            uint8_t slot = k->pending_profile;
            k->pending_profile = 0u;
            wb_profile_request(slot);
        }
    }
    if (!k->cfg->hooks.module_power || wb_kbd_ready(k)) {
        if (k->cfg->hooks.module_power && wb_mode() != WB_MODE_USB) {
            k->saved_profile = wb_profile();
        }
        dispatch_events(k);
    }
    sync_task(k);
    power_task(k);
}

/**
  * @fn      wb_kbd_process_record
  * @brief   处理键盘记录：睡眠唤醒、输入活动与无线控制键码。
  * @param   k: 应用库句柄
  * @param   keycode: QMK 键码
  * @param   record: QMK 按键记录
  * @retval  true: 交给后续 QMK 处理；false: 已消费或唤醒键被抑制
  * @note    睡眠时按键先唤醒；默认吞掉唤醒键不上报，可通过策略位
  *         WB_KBD_POLICY_REPORT_WAKE_KEY 让唤醒键同时上报。
  */
bool wb_kbd_process_record(wb_kbd_t *k, uint16_t keycode, keyrecord_t *record) {
    if (!k || !k->cfg || !record) {
        return true;
    }
    if (!k->started) {
        return true; /* 无线模块尚未启动，不拦键 */
    }
    if (k->power == WB_KBD_POWER_SLEEP) {
        (void)wb_kbd_wake(k);
        if (!(k->cfg->policy.flags & WB_KBD_POLICY_REPORT_WAKE_KEY)) {
            return false; /* 唤醒键默认只唤醒，不上报 */
        }
    } else {
        note_activity(k);
    }
    if (!record->event.pressed) {
        return true;
    }
    if (keycode < WB_MODE_NEXT || keycode > WB_UNPAIR_ALL) {
        return true;
    }
    switch (keycode) {
        case WB_MODE_NEXT:
            wb_kbd_mode_next(k);
            break;
        case WB_KC_USB:
            wb_kbd_mode_set(k, WB_KBD_MODE_USB);
            break;
        case WB_KC_BLE:
            wb_kbd_mode_set(k, WB_KBD_MODE_BLE);
            break;
        case WB_KC_2G4:
            wb_kbd_mode_set(k, WB_KBD_MODE_2G4);
            break;
        case WB_PAIR:
            wb_kbd_pair(k);
            break;
        case WB_UNPAIR:
            wb_kbd_unpair(k);
            break;
        case WB_RESET:
            wb_kbd_reset_module(k);
            break;
        case WB_HOST_NEXT:
            wb_kbd_profile_next(k);
            break;
        case WB_HOST_PREV:
            wb_kbd_profile_prev(k);
            break;
        case WB_PROFILE_1:
            wb_kbd_profile_set(k, 1u);
            break;
        case WB_PROFILE_2:
            wb_kbd_profile_set(k, 2u);
            break;
        case WB_PROFILE_3:
            wb_kbd_profile_set(k, 3u);
            break;
        case WB_UNPAIR_ALL:
            wb_kbd_unpair_all(k);
            break;
        default:
            break;
    }
    return false;
}
