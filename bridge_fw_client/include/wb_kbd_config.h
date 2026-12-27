/**
  ******************************************************************************
  * @file    wb_kbd_config.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-24
  * @brief   三模键盘无线应用库（wb_kbd）集中配置头文件。
  *          统一集中所有可调默认参数、内部时序与策略位，并全部使用 #ifndef
  *          包裹：默认直接使用本文件数值，cfg 字段填 0 即回落到这里的默认；
  *          需要板级覆盖时，可在 rules.mk 中通过 OPT_DEFS += -D宏=值 覆盖，
  *          或在包含 wb_kbd.h 之前先 #define 同名宏。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 QMK 三模键盘无线应用库（bridge_fw_client）。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#pragma once

/* ------------------------------ 字符串上限 ------------------------------ */
/* 由模组协议规定的字段长度上限，一般无需修改。 */
#ifndef WB_KBD_USB_TEXT_MAX
#    define WB_KBD_USB_TEXT_MAX 21u /*!< 接收器 USB 产品/厂商字符串上限 */
#endif
#ifndef WB_KBD_BLE_TEXT_MAX
#    define WB_KBD_BLE_TEXT_MAX 24u /*!< BLE DIS 制造商/产品名称上限 */
#endif
#ifndef WB_KBD_BLE_NAME_MAX
#    define WB_KBD_BLE_NAME_MAX 12u /*!< BLE 设备名（产品部分）上限 */
#endif

/* ------------------------------ 链路默认参数 ------------------------------ */
#ifndef WB_KBD_DEFAULT_BAUD
#    define WB_KBD_DEFAULT_BAUD 921600u /*!< link.baud 为 0 时使用的串口波特率 */
#endif
#ifndef WB_KBD_DEFAULT_PROFILES
#    define WB_KBD_DEFAULT_PROFILES 3u /*!< identity.max_ble_profiles 为 0 时的 BLE 槽数（上限 3） */
#endif

/* ------------------------------ 电量默认参数 ------------------------------ */
#ifndef WB_KBD_DEFAULT_LOW_PCT
#    define WB_KBD_DEFAULT_LOW_PCT 20u /*!< battery.low_pct 为 0 时的低电量阈值 */
#endif
#ifndef WB_KBD_DEFAULT_CRIT_PCT
#    define WB_KBD_DEFAULT_CRIT_PCT 5u /*!< battery.crit_pct 为 0 时的严重低电量阈值 */
#endif
#ifndef WB_KBD_DEFAULT_BATT_PERIOD_MS
#    define WB_KBD_DEFAULT_BATT_PERIOD_MS 1000u /*!< battery.sample_period_ms 为 0 时的采样周期 */
#endif

/* ------------------------------ 功耗状态机默认参数 ------------------------------ */
#ifndef WB_KBD_DEFAULT_IDLE_MS
#    define WB_KBD_DEFAULT_IDLE_MS 60000u /*!< policy.idle_timeout_ms 为 0 时进入 IDLE 的空闲时间 */
#endif
#ifndef WB_KBD_DEFAULT_STANDBY_MS
#    define WB_KBD_DEFAULT_STANDBY_MS 300000u /*!< policy.standby_timeout_ms 为 0 时进入 STANDBY 的空闲时间 */
#endif
#ifndef WB_KBD_DEFAULT_SLEEP_MS
#    define WB_KBD_DEFAULT_SLEEP_MS 1800000u /*!< policy.sleep_timeout_ms 为 0 时进入 SLEEP 的空闲时间 */
#endif
#ifndef WB_KBD_DEFAULT_WAKE_GUARD_MS
#    define WB_KBD_DEFAULT_WAKE_GUARD_MS 2000u /*!< policy.wake_guard_ms 为 0 时的唤醒防抖窗口 */
#endif

/* ------------------------------ 内部时序 ------------------------------ */
/* 以下参数用于内部状态机超时控制，一般无需修改。 */
#ifndef WB_KBD_SYNC_TIMEOUT_MS
#    define WB_KBD_SYNC_TIMEOUT_MS 5000u /*!< 身份同步整体超时时间，超时后本轮同步结束 */
#endif
#ifndef WB_KBD_SLEEP_RETRY_MS
#    define WB_KBD_SLEEP_RETRY_MS 30000u /*!< 深睡请求失败后的重试冷却时间 */
#endif
#ifndef WB_KBD_SLEEP_ACK_TIMEOUT_MS
#    define WB_KBD_SLEEP_ACK_TIMEOUT_MS 5000u /*!< 等待深睡 ACK 与队列排空的超时时间 */
#endif
#ifndef WB_KBD_ACTIVITY_UNAVAILABLE
#    define WB_KBD_ACTIVITY_UNAVAILABLE 0xFFFFFFFFu /*!< 空闲计时不可用标记，勿修改 */
#endif

/* ------------------------------ 策略位 ------------------------------ */
/* cfg.policy.flags 的位定义；0 表示全部默认（USB 优先、断线重连、身份同步、
 * 功耗管理、唤醒键不上报、BLE 电量上报开启）。 */
#define WB_KBD_POLICY_NO_USB_PRIORITY (1u << 0)       /*!< 忽略硬件自动 USB 优先，仅保留显式切换 */
#define WB_KBD_POLICY_NO_RESTORE (1u << 1)            /*!< 拔掉 USB 后不恢复上次无线模式 */
#define WB_KBD_POLICY_NO_IDENTITY_SYNC (1u << 2)      /*!< 不在开机后自动同步身份配置 */
#define WB_KBD_POLICY_NO_SLEEP (1u << 3)              /*!< 关闭自动功耗管理，始终停留在 ACTIVE */
#define WB_KBD_POLICY_REPORT_WAKE_KEY (1u << 4)       /*!< 唤醒键同时也上报（默认仅唤醒不上报） */
#define WB_KBD_POLICY_NO_BLE_BATTERY_REPORT (1u << 5) /*!< 关闭模组 BLE 电量上报 */
#define WB_KBD_POLICY_NO_WAKE_ON_USB (1u << 6)        /*!< 深睡时不因 USB 插入唤醒 */
#define WB_KBD_POLICY_NO_WAKE_ON_CHARGE (1u << 7)     /*!< 深睡时不因充电插入唤醒 */
