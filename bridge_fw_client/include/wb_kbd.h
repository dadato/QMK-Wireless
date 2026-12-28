/**
  ******************************************************************************
  * @file    wb_kbd.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-24
  * @brief   三模键盘无线应用库（wb_kbd）对外接口。
  *          在 bridge_fw_client 通讯库之上提供键盘级、面向对象的封装：
  *          一个不透明句柄 wb_kbd_t + 方法函数 + 事件回调；
  *          默认开启 USB 优先、断线重连、身份同步、电量/充电监测与功耗管理；
  *          配置零值即默认值，键盘只需给出引脚、身份与板级电量采样。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 QMK 三模键盘无线应用库（bridge_fw_client）。
  * 可调默认参数、内部时序与策略位统一集中在 wb_kbd_config.h。
  *
  * QMK 最小接入（键盘 .c 文件）：
  *   #include "wb_kbd.h"
  *   static const wb_kbd_cfg_t kb_cfg = {
  *       .link = { .tx_line = PAL_LINE(GPIOA, 9), .rx_line = PAL_LINE(GPIOA, 10) },
  *       .identity = { .usb_vid = 0x3A27, .usb_pid = 0xFFC1, .ble_name = "KB-BT1" },
  *       .battery = { .sample = board_batt_sample },
  *   };
  *   static wb_kbd_t kb;
  *   void keyboard_post_init_kb(void) { wb_kbd_init(&kb, &kb_cfg); }
  *   void housekeeping_task_kb(void)  { wb_kbd_task(&kb); }
  *   bool process_record_kb(uint16_t kc, keyrecord_t *rec) {
  *       if (!wb_kbd_process_record(&kb, kc, rec)) return false;
  *       return process_record_user(kc, rec);
  *   }
  * rules.mk 中加入 wb_kbd.c 与 wb_kbd_qmk.c（QMK 适配，提供 USB 在位与空闲检测）。
  * 键码沿用 wb_keycodes.h 的 WB_MODE_NEXT / WB_PAIR / WB_PROFILE_1..3 等。
  *
  ******************************************************************************
  */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "wb_kbd_config.h"
#include "wb_board.h"
#include "wb_types.h"
#include "action.h" /* QMK keyrecord_t */

/**
  * @brief  三模键盘应用库句柄（不透明对象）
  *
  * 由用户静态分配后传入 wb_kbd_init()，内部字段由库维护，请勿直接读写。
  */
typedef struct wb_kbd_s wb_kbd_t;

/**
  * @brief  三模工作模式
  *
  * 数值与 wb_types.h 中逻辑模式的语义对齐，供上层 UI/OLED 显示使用。
  */
typedef enum {
    WB_KBD_MODE_USB = 0, /*!< USB 直连模式 */
    WB_KBD_MODE_BLE = 1, /*!< BLE 无线模式 */
    WB_KBD_MODE_2G4 = 2, /*!< 2.4G Dongle 模式 */
} wb_kbd_mode_t;

/**
  * @brief  无线链路状态
  *
  * 数值与 wb_types.h 的 WB_WL_* 对齐，便于快照直接透传到板级显示层。
  */
typedef enum {
    WB_KBD_WL_USB = 0,         /*!< USB 直连 */
    WB_KBD_WL_IDLE = 1,        /*!< 空闲 */
    WB_KBD_WL_BLE_PAIRING = 2, /*!< BLE 配对中 */
    WB_KBD_WL_2G4_PAIRING = 3, /*!< 2.4G 配对中 */
    WB_KBD_WL_BLE_LINKED = 4,  /*!< BLE 已连接 */
    WB_KBD_WL_2G4_LINKED = 5,  /*!< 2.4G 已连接 */
    WB_KBD_WL_BLE_DISCONN = 6, /*!< BLE 断开 */
    WB_KBD_WL_2G4_DISCONN = 7, /*!< 2.4G 断开 */
    WB_KBD_WL_SLEEP = 9,       /*!< 应用层 OFFLINE/深睡 */
    WB_KBD_WL_UNKNOWN = 0xFF,  /*!< 未知 */
} wb_kbd_wl_t;

/**
  * @brief  应用层功耗状态
  */
typedef enum {
    WB_KBD_POWER_ACTIVE = 0,  /*!< 正常收发 */
    WB_KBD_POWER_IDLE,        /*!< 空闲状态，外设可由板级/用户关闭 */
    WB_KBD_POWER_STANDBY,     /*!< 模组软离线（0x39 OFFLINE），UART 可恢复 */
    WB_KBD_POWER_SLEEP,       /*!< 模组深睡（0x51 DEEP_SLEEP），仅 UART RX 唤醒 */
} wb_kbd_power_state_t;

/**
  * @brief  应用库事件类型
  */
typedef enum {
    WB_KBD_EVT_READY = 0,       /*!< 首次收到模组 STATUS，连接已就绪 */
    WB_KBD_EVT_MODE_CHANGED,    /*!< 模式变化，data.mode 为新模式 */
    WB_KBD_EVT_PROFILE_CHANGED, /*!< BLE 槽位变化，data.profile 为新槽位 */
    WB_KBD_EVT_LINK_UP,         /*!< 无线链路已连接 */
    WB_KBD_EVT_LINK_DOWN,       /*!< 无线链路断开 */
    WB_KBD_EVT_USB_PLUGGED,     /*!< USB 插入 */
    WB_KBD_EVT_USB_UNPLUGGED,   /*!< USB 拔出 */
    WB_KBD_EVT_BATTERY_CHANGED, /*!< 电量变化，data.battery_pct / battery_mv */
    WB_KBD_EVT_BATTERY_LOW,     /*!< 电量降到低电量阈值 */
    WB_KBD_EVT_BATTERY_CRITICAL,/*!< 电量降到严重低电量阈值 */
    WB_KBD_EVT_CHARGING_CHANGED,/*!< 充电状态变化，data.charging */
    WB_KBD_EVT_SLEEP_ENTER,     /*!< 模组已进入深睡 */
    WB_KBD_EVT_SLEEP_EXIT,      /*!< 已发出唤醒，恢复运行 */
    WB_KBD_EVT_MODULE_LOST,     /*!< 模组通讯失联 */
    WB_KBD_EVT_MODULE_RECOVERED,/*!< 模组通讯恢复 */
    WB_KBD_EVT_ERROR,           /*!< 协议错误，data.error 为错误码 */
} wb_kbd_evt_t;

/**
  * @brief  事件回调携带的数据
  */
typedef struct {
    wb_kbd_evt_t id;          /*!< 事件类型 */
    uint8_t      mode;        /*!< 新模式（MODE_CHANGED 有效） */
    uint8_t      profile;     /*!< 新槽位（PROFILE_CHANGED 有效） */
    uint8_t      battery_pct; /*!< 电量百分比（BATTERY_CHANGED 有效） */
    uint16_t     battery_mv;  /*!< 电池电压 mV（BATTERY_CHANGED 有效） */
    bool         charging;    /*!< 充电状态（CHARGING_CHANGED 有效） */
    uint8_t      error;       /*!< 错误码（ERROR 有效） */
} wb_kbd_event_t;

/**
  * @brief  状态快照：OLED/LED 一次取值即可显示全部信息
  */
typedef struct {
    wb_kbd_mode_t        mode;       /*!< 当前模式 */
    wb_kbd_wl_t          wl;         /*!< 无线状态 */
    wb_kbd_power_state_t power;      /*!< 功耗状态 */
    uint8_t              profile;    /*!< BLE 槽位 1..3 */
    bool                 linked;     /*!< 无线链路是否已连接 */
    bool                 usb_present;/*!< USB 是否在位 */
    bool                 charging;   /*!< 是否正在充电 */
    uint8_t              batt_pct;   /*!< 电量百分比 */
    uint16_t             batt_mv;    /*!< 电池电压 mV */
    bool                 batt_low;   /*!< 是否低电量 */
    bool                 batt_crit;  /*!< 是否严重低电量 */
    uint8_t              led;        /*!< 键盘 LED 位图 */
} wb_kbd_snapshot_t;

/**
  * @brief  板级电量采样回调
  * @param  mv: 输出电池电压，单位 mV
  * @param  pct: 输出电量百分比 0..100
  * @param  charging: 输出充电状态位
  * @retval true: 采样成功；false: 板级无电池或采样不可用
  */
typedef bool (*wb_kbd_batt_sample_fn)(uint16_t *mv, uint8_t *pct, bool *charging);

/**
  * @brief  链路配置：模组接线与串口参数
  *
  * 未接的引脚填 PAL_NOLINE；其余字段填 0 使用 wb_kbd_config.h 默认值。
  */
typedef struct {
    ioline_t tx_line;       /*!< 模组 UART TX 引脚 */
    ioline_t rx_line;       /*!< 模组 UART RX 引脚 */
    ioline_t mode_line;     /*!< 模式选择输入脚；PAL_NOLINE 表示未接 */
    ioline_t pair_line;     /*!< 配对触发输入脚；PAL_NOLINE 表示未接 */
    ioline_t nreset_line;   /*!< 模组复位输出脚；PAL_NOLINE 表示未接 */
    uint32_t uart_pal_mode; /*!< UART TX/RX 的 PAL 复用模式；0 使用通讯库默认 */
    uint32_t baud;          /*!< 串口波特率；0 使用 WB_KBD_DEFAULT_BAUD */
} wb_kbd_link_cfg_t;

/**
  * @brief  身份配置：接收器 USB 标识与 BLE 设备信息
  *
  * 字符串需为可打印 ASCII 且长度不超过对应上限；填 0 或 NULL 表示不同步该项。
  */
typedef struct {
    uint16_t    usb_vid;          /*!< 接收器 USB VID；0 不同步 VID/PID */
    uint16_t    usb_pid;          /*!< 接收器 USB PID；0 不同步 VID/PID */
    const char *usb_manufacturer; /*!< 接收器 USB 厂商名，最长 21 字节 */
    const char *usb_product;      /*!< 接收器 USB 产品名，最长 21 字节 */
    const char *ble_manufacturer; /*!< BLE DIS 制造商名，最长 24 字节 */
    const char *ble_product;      /*!< BLE DIS 产品名，最长 24 字节 */
    const char *ble_name;         /*!< BLE 设备名（产品部分），最长 12 字节 */
    uint8_t     max_ble_profiles; /*!< BLE 槽数；0 使用 WB_KBD_DEFAULT_PROFILES */
} wb_kbd_identity_cfg_t;

/**
  * @brief  电量配置：板级采样回调与阈值
  */
typedef struct {
    wb_kbd_batt_sample_fn sample;           /*!< 板级采样；NULL 时退回模组 STATUS 电量 */
    uint8_t               low_pct;          /*!< 低电量阈值；0 使用默认 20 */
    uint8_t               crit_pct;         /*!< 严重低电量阈值；0 使用默认 5 */
    uint16_t              sample_period_ms; /*!< 采样周期；0 使用默认 1000ms */
} wb_kbd_battery_cfg_t;

/**
  * @brief  功耗与行为策略配置
  *
  * 所有超时填 0 使用 wb_kbd_config.h 中的默认值（60s/5min/30min/2s）。
  */
typedef struct {
    uint32_t flags;              /*!< WB_KBD_POLICY_* 位掩码；0 为全部默认 */
    uint32_t idle_timeout_ms;    /*!< 进入 IDLE 的空闲时间；0 使用默认 60000ms */
    uint32_t standby_timeout_ms; /*!< 进入 STANDBY 的空闲时间；0 使用默认 300000ms */
    uint32_t sleep_timeout_ms;   /*!< 进入 SLEEP 的空闲时间；0 使用默认 1800000ms */
    uint16_t wake_guard_ms;      /*!< 唤醒防抖窗口；0 使用默认 2000ms */
} wb_kbd_policy_cfg_t;

/**
  * @brief  板级钩子：USB 检测、空闲计时、低功耗与事件回调
  *
  * 所有回调均可为 NULL，NULL 时使用 wb_kbd_qmk.c 的 QMK 默认实现或内部计时。
  */
typedef struct {
    bool (*usb_present)(void);                     /*!< USB 在位检测；NULL 使用 QMK 默认 */
    uint32_t (*idle_elapsed_ms)(void);             /*!< 输入空闲计时；NULL 使用 QMK 默认 */
    void (*mcu_sleep)(void);                       /*!< 进入 SLEEP 时调用，不可阻塞 */
    void (*module_power)(bool on);                /*!< 非阻塞电源开关；存在即支持硬断电，库等待100ms后恢复UART */
    void (*mcu_wake)(void);                        /*!< 退出 SLEEP 时调用 */
    void (*on_event)(void *ctx, const wb_kbd_t *kbd, const wb_kbd_event_t *evt); /*!< 事件回调，任务上下文调用 */
    void *ctx;                                     /*!< 透传给 on_event 的用户上下文 */
} wb_kbd_hooks_t;

/**
  * @brief  应用库总配置
  */
typedef struct {
    wb_kbd_link_cfg_t     link;     /*!< 链路与引脚配置 */
    wb_kbd_identity_cfg_t identity; /*!< USB/BLE 身份配置 */
    wb_kbd_battery_cfg_t  battery;  /*!< 电量采样配置 */
    wb_kbd_policy_cfg_t   policy;   /*!< 功耗与行为策略配置 */
    wb_kbd_hooks_t        hooks;    /*!< 板级钩子与事件回调 */
} wb_kbd_cfg_t;

/**
  * @brief  应用库句柄实体（用户静态分配，字段由库维护，请勿直接访问）
  */
struct wb_kbd_s {
    const wb_kbd_cfg_t *cfg;            /*!< 用户配置指针，生命周期需覆盖运行期 */
    uint32_t            idle_ms;        /*!< 生效的 IDLE 超时 */
    uint32_t            standby_ms;     /*!< 生效的 STANDBY 超时 */
    uint32_t            sleep_ms;       /*!< 生效的 SLEEP 超时 */
    uint16_t            wake_guard_ms;  /*!< 生效的唤醒防抖窗口 */
    uint8_t             low_pct;        /*!< 生效的低电量阈值 */
    uint8_t             crit_pct;       /*!< 生效的严重低电量阈值 */
    uint16_t            batt_period_ms; /*!< 生效的电量采样周期 */
    bool                module_on, module_starting, usb_last;
    uint32_t            module_on_ms;
    bool                restart_pending;
    uint32_t            restart_off_ms;
    uint8_t             saved_profile, start_mode;
    bool                started;        /*!< 是否已完成首次 wb_init */
    bool                have_status;    /*!< 是否收到过模组 STATUS */
    bool                ready_emitted;  /*!< 是否已发出 READY 事件 */
    bool                prev_valid;     /*!< 上一拍快照是否有效 */
    bool                force_idle;     /*!< 用户强制立即进入空闲/休眠 */
    uint8_t             power;          /*!< 当前功耗状态 wb_kbd_power_state_t */
    uint8_t             last_wireless_mode; /*!< 最近一次非 USB 模式，用于 USB 拔出恢复 */
    uint8_t             sleep_req_state;    /*!< 深睡请求状态：0 空闲，1 等 ACK */
    uint8_t             sync_step;      /*!< 身份同步当前步骤 */
    bool                sync_active;    /*!< 身份同步是否进行中 */
    bool                sync_done;      /*!< 身份同步是否已完成 */
    bool                offline_sent;   /*!< 是否已发送 OFFLINE(1) 离线 */
    uint8_t             pending_profile; /*!< 待 BLE 模式生效后切换的槽位 1..3；0 表示无 */
    uint8_t             pending_ctrl_req;/*!< 待模块就绪后下发的控制请求；WB_REQ_COUNT 表示无 */
    uint8_t             pending_ctrl_arg;
    uint32_t            sync_retry_ms;  /*!< 身份同步失败后的重试时刻 */
    bool                suspended;      /*!< 板级 suspend 标记 */
    uint32_t            last_activity_ms; /*!< 最近一次活动时刻 */
    uint32_t            wake_ms;        /*!< 最近一次唤醒时刻 */
    uint32_t            sleep_req_ms;   /*!< 深睡请求发出时刻 */
    uint32_t            sleep_retry_at; /*!< 深睡失败后的下次重试时刻 */
    uint32_t            last_sleep_sample_ms; /*!< 睡眠期间最近一次电量采样时刻 */
    uint32_t            sync_ms;        /*!< 当前同步步骤起始时刻 */
    bool                prev_comm_lost; /*!< 上一拍通讯失联状态 */
    uint8_t             prev_tx_error;  /*!< 上一拍协议错误码 */
    wb_kbd_snapshot_t   prev;           /*!< 上一拍状态快照，用于事件差分 */
    uint8_t             last_error;     /*!< 最近一次错误码 */
};

/* ------------------------------ 生命周期 ------------------------------ */

/**
  * @brief  初始化应用库并绑定运行时板级配置
  * @param  k: 应用库句柄，由用户静态分配
  * @param  cfg: 应用配置，生命周期需覆盖运行期
  * @retval true: 初始化成功；false: 参数非法
  * @note   实际 wb_init() 推迟到第一次 wb_kbd_task()，以适配 QMK 在
  *         keyboard_post_init 之后才安装 USB 驱动的时序。
  */
bool wb_kbd_init(wb_kbd_t *k, const wb_kbd_cfg_t *cfg);
/* init后、首次task前恢复EEPROM偏好，USB仍优先。 */
bool wb_kbd_restore(wb_kbd_t *k, wb_kbd_mode_t mode, uint8_t profile);
/* 支持硬断电时立即断电，task等待至少20ms后上电，再等100ms恢复UART。
 * 显式mode_set/pair或USB在位变化取消待重启；无电源钩子返回false。 */
bool wb_kbd_restart_module(wb_kbd_t *k);
/* 模组已收到STATUS且启动/模式/槽位事务均排空，可保存当前偏好。 */
bool wb_kbd_ready(const wb_kbd_t *k);

/**
  * @brief  应用库周期任务
  * @param  k: 应用库句柄
  * @retval None
  * @note   放在 housekeeping_task_kb() 中周期调用；任务内部完成协议收发、
  *         事件分发、身份同步与功耗状态机。
  */
void wb_kbd_task(wb_kbd_t *k);

/**
  * @brief  处理键盘记录（键码与输入活动）
  * @param  k: 应用库句柄
  * @param  keycode: QMK 键码
  * @param  record: QMK 按键记录
  * @retval true: 交给后续 QMK 处理；false: 已消费或唤醒键被抑制
  * @note   放在 process_record_kb() 中调用。睡眠时按键先触发唤醒，
  *         默认吞掉唤醒键不上报（可用 WB_KBD_POLICY_REPORT_WAKE_KEY 放开）。
  */
bool wb_kbd_process_record(wb_kbd_t *k, uint16_t keycode, keyrecord_t *record);

/* ------------------------------ 模式 / 槽位 / 配对 ------------------------------ */

/**
  * @brief  请求切换到指定三模模式
  * @param  k: 应用库句柄
  * @param  mode: 目标模式
  * @retval None
  * @note   睡眠中调用会先唤醒；USB 模式下会记录最近无线模式用于拔出恢复。
  */
void          wb_kbd_mode_set(wb_kbd_t *k, wb_kbd_mode_t mode);

/**
  * @brief  读取当前生效模式
  * @param  k: 应用库句柄
  * @retval 当前模式（直接映射通讯库模式值）
  */
wb_kbd_mode_t wb_kbd_mode_get(const wb_kbd_t *k);

/**
  * @brief  按 USB → BLE → 2.4G → USB 顺序切换模式
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_mode_next(wb_kbd_t *k);

/**
  * @brief  切换到指定 BLE 槽位
  * @param  k: 应用库句柄
  * @param  slot: 槽位号 1..max_ble_profiles，越界直接忽略
  * @retval None
  */
void          wb_kbd_profile_set(wb_kbd_t *k, uint8_t slot);

/**
  * @brief  切换到下一个 BLE 槽位（循环）
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_profile_next(wb_kbd_t *k);

/**
  * @brief  切换到上一个 BLE 槽位（循环）
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_profile_prev(wb_kbd_t *k);

/**
  * @brief  发起配对
  * @param  k: 应用库句柄
  * @retval None
  * @note   USB 模式下按最近无线模式进入 BLE/2.4G 配对；无线模式下按当前模式配对。
  */
void          wb_kbd_pair(wb_kbd_t *k);

/**
  * @brief  清除当前无线绑定信息
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_unpair(wb_kbd_t *k);

/**
  * @brief  清除全部绑定信息（当前实现等同 wb_kbd_unpair）
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_unpair_all(wb_kbd_t *k);

/**
  * @brief  软复位模组
  * @param  k: 应用库句柄
  * @retval None
  */
void          wb_kbd_reset_module(wb_kbd_t *k);

/**
  * @brief  查询无线链路是否已连接
  * @param  k: 应用库句柄
  * @retval true: 已连接；false: 未连接或处于 STANDBY/SLEEP
  */
bool          wb_kbd_linked(const wb_kbd_t *k);

/**
  * @brief  查询无线链路状态枚举
  * @param  k: 应用库句柄
  * @retval 无线状态；STANDBY/SLEEP 归一为 WB_KBD_WL_SLEEP
  */
wb_kbd_wl_t wb_kbd_link_state(const wb_kbd_t *k);

/**
  * @brief  查询当前功耗状态
  * @param  k: 应用库句柄
  * @retval 功耗状态枚举
  */
wb_kbd_power_state_t wb_kbd_power_state(const wb_kbd_t *k);

/**
  * @brief  查询是否正在充电
  * @param  k: 应用库句柄
  * @retval true: 充电中
  */
bool wb_kbd_charging(const wb_kbd_t *k);

/**
  * @brief  查询电量百分比
  * @param  k: 应用库句柄
  * @retval 0..100 的百分比；未知时为 0
  */
uint8_t wb_kbd_batt_pct(const wb_kbd_t *k);

/**
  * @brief  查询电池电压
  * @param  k: 应用库句柄
  * @retval 电压 mV；未知时为 0
  */
uint16_t wb_kbd_batt_mv(const wb_kbd_t *k);

/**
  * @brief  查询是否处于低电量
  * @param  k: 应用库句柄
  * @retval true: 电量低于低电量阈值且未到严重低电量
  */
bool wb_kbd_batt_low(const wb_kbd_t *k);

/**
  * @brief  查询是否处于严重低电量
  * @param  k: 应用库句柄
  * @retval true: 电量低于严重低电量阈值
  */
bool wb_kbd_batt_crit(const wb_kbd_t *k);

/**
  * @brief  查询键盘 LED 状态位图
  * @param  k: 应用库句柄
  * @retval LED 位图
  */
uint8_t wb_kbd_led(const wb_kbd_t *k);

/**
  * @brief  一次性读取完整状态快照
  * @param  k: 应用库句柄
  * @param  out: 输出快照，调用方分配
  * @retval None
  */
void wb_kbd_snapshot(const wb_kbd_t *k, wb_kbd_snapshot_t *out);

/* ------------------------------ 身份配置 ------------------------------ */

/**
  * @brief  立即重新下发 cfg.identity 中的身份配置
  * @param  k: 应用库句柄
  * @retval true: 已受理并开始同步；false: 参数或状态不允许
  * @note   开机后已自动同步一次；运行中修改身份后可用该接口重发。
  */
bool wb_kbd_apply_identity(wb_kbd_t *k);

/* ------------------------------ 功耗控制 ------------------------------ */

/**
  * @brief  通知一次外部活动（按键/指针等）
  * @param  k: 应用库句柄
  * @retval None
  * @note   重置空闲计时并退出 IDLE/STANDBY；QMK 下 wb_kbd_process_record
  *         已自动调用，一般无需手动调用。
  */
void wb_kbd_activity(wb_kbd_t *k);

/**
  * @brief  立即请求休眠
  * @param  k: 应用库句柄
  * @retval true: 已进入 SLEEP；false: 尚未满足休眠条件（后续任务继续推进）
  * @note   满足队列空闲且不在 USB 等条件后进入 SLEEP；首次调用通常先进入
  *         STANDBY，再由周期任务完成深睡。
  */
bool wb_kbd_sleep_now(wb_kbd_t *k);

/**
  * @brief  从睡眠唤醒
  * @param  k: 应用库句柄
  * @retval true: 本次确实由 SLEEP 唤醒；false: 非睡眠状态，仅刷新活动计时
  */
bool wb_kbd_wake(wb_kbd_t *k);

/**
  * @brief  标记系统进入挂起（可选）
  * @param  k: 应用库句柄
  * @retval None
  * @note   可接到 QMK suspend_power_down_kb()，加速进入空闲/休眠。
  */
void wb_kbd_suspend(wb_kbd_t *k);

/**
  * @brief  标记系统退出挂起并唤醒（可选）
  * @param  k: 应用库句柄
  * @retval None
  * @note   可接到 QMK suspend_wakeup_init_kb()。
  */
void wb_kbd_wakeup(wb_kbd_t *k);

/* ------------------------------ 弱符号钩子 ------------------------------ */

/**
  * @brief  板级 USB 在位检测弱钩子
  * @retval true: USB 已枚举或挂起
  * @note   wb_kbd_qmk.c 在 QMK 构建中提供强实现；非 QMK 可用 cfg.hooks 覆盖。
  */
bool wb_kbd_board_usb_present(void);

/**
  * @brief  板级输入空闲计时弱钩子
  * @retval 距离上次输入的毫秒数；WB_KBD_ACTIVITY_UNAVAILABLE 表示不可用
  * @note   wb_kbd_qmk.c 在 QMK 构建中提供强实现；不可用时回退内部计时。
  */
uint32_t wb_kbd_board_idle_elapsed_ms(void);
