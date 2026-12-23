/**
  ******************************************************************************
  * @file    link_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   无线链路上下文定义：状态、待发队列与后端操作表。
  *          把 BLE 模组侧与接收器（dongle）侧的差异收敛成两张后端操作表，
  *          链路状态机只操作本上下文，不直接调用任何 SDK。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef LINK_CONTEXT_H
#define LINK_CONTEXT_H

#include "common_types.h"
#include "device_state.h"
#include "hal_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 容量与常量 ------------------------------ */

#define LINK_CHANNEL_COUNT 3u               /*!< BLE 通道数量 */
#define LINK_BOND_SLOT_COUNT 4u             /*!< 接收器侧的配对信息槽位数 */
#define LINK_TX_CREDIT_DEFAULT 8u           /*!< 每连接初始的发送信用额度 */
#define LINK_PENDING_REPORT_DEPTH 16u       /*!< 待发 HID 队列深度 */
#define LINK_PENDING_REPORT_DATA_MAX 74u    /*!< 单条待发报表的最大数据长度 */

/**
  * @brief  待发 HID 报表：链路忙时先在此排队，连接成功或发送完成后再冲出去。
  */
typedef struct {
    uint8_t report_id;                                  /*!< 报表 ID */
    uint8_t length;                                     /*!< 数据有效字节数 */
    uint8_t data[LINK_PENDING_REPORT_DATA_MAX];         /*!< 报表数据 */
} link_pending_report_t;

/**
  * @brief  GAP 事件的归一化编号，屏蔽两套 SDK 的差异。
  */
typedef enum {
    LINK_GAP_EVT_ADVERTISING_END = 0,   /*!< 广播结束 */
    LINK_GAP_EVT_CONNECTED,             /*!< 连接建立 */
    LINK_GAP_EVT_DISCONNECTED,          /*!< 连接断开 */
    LINK_GAP_EVT_ENCRYPTED,             /*!< 链路加密完成 */
    LINK_GAP_EVT_MTU_UPDATED,           /*!< MTU 协商完成 */
    LINK_GAP_EVT_PARAM_UPDATED,         /*!< 连接参数更新完成 */
    LINK_GAP_EVT_PARAM_REJECTED,        /*!< 连接参数更新被拒 */
} link_gap_event_id_t;

/**
  * @brief  归一化后的 GAP 事件。
  */
typedef struct {
    link_gap_event_id_t id;         /*!< 事件编号 */
    uint8_t conidx;                 /*!< 连接索引 */
    uint8_t status;                 /*!< 事件状态码，0 表示成功 */
    uint8_t reason;                 /*!< 断开原因码（仅断连事件有效） */
    uint8_t peer_addr_type;         /*!< 对端地址类型 */
    const uint8_t *peer_address;    /*!< 指向 6 字节对端地址，仅在事件回调期间有效 */
} link_gap_event_t;

/* ------------------------------ BLE 模组后端 ------------------------------ */

/**
  * @brief  BLE 模组侧的链路后端操作表，由模组 SDK 适配层实现。
  */
typedef struct {
    bool (*init)(void);                                         /*!< 初始化协议栈 */
    bool (*set_running_address)(const uint8_t address[6]);      /*!< 设置运行期广播地址 */
        /*
     * is_directed 与 is_pairing 两个标志完整描述了广播类型。
     * duration 是 SDK 的广播时长（0 = 一直广播到被停止）。
     */
    bool (*start_advertising)(bool is_directed, bool is_pairing, uint16_t duration);  /*!< 开始广播 */
    bool (*stop_advertising)(void);                             /*!< 停止广播 */
    bool (*disconnect)(uint8_t conidx);                         /*!< 主动断开指定连接 */
    bool (*send_report)(uint8_t report_id, const uint8_t *data, uint16_t length);  /*!< 发送 HID 报表 */
    bool (*delete_all_bonds)(void);                             /*!< 删除全部配对信息 */
    bool (*update_connection_params)(uint8_t conidx, uint16_t interval,
                                     uint16_t latency, uint16_t timeout);   /*!< 请求更新连接参数 */
    bool (*set_latency_enabled)(uint8_t conidx, bool is_enabled);           /*!< 开关从机延迟 */
    bool (*request_mtu_exchange)(uint8_t conidx);               /*!< 请求 MTU 协商 */
    bool (*notify_battery)(uint8_t percent);                    /*!< 上报电量 */
        /*
     * 设置蓝牙名称里的产品部分。通道后缀和 flash 副本由后端自己管；
     * length 传 0 表示恢复出厂默认。
     * 调用方负责停/重开广播，让新名字无需重启就出现在空中。
     */
    bool (*set_device_name)(const char *name, uint8_t length);
    bool (*save_peer)(const uint8_t address[6], uint8_t addr_type);         /*!< 保存对端配对信息 */
} link_ble_backend_t;

/* ------------------------------ 接收器后端 ------------------------------ */

/**
  * @brief  接收器（dongle）侧的链路后端操作表，由 dongle SDK 适配层实现。
  */
typedef struct {
    bool (*init)(void);                                                      /*!< 初始化射频与配对存储 */
    bool (*start_advertising)(bool is_directed, bool is_pairing, uint16_t duration);  /*!< 开始广播 */
    bool (*stop_advertising)(void);                                          /*!< 停止广播 */
    /* D-06：连接成功后取消定向广播的重试定时器。 */
    bool (*on_connected)(void);
    bool (*disconnect)(uint8_t conidx);                                      /*!< 主动断开指定连接 */
    bool (*send_report)(const uint8_t *data, uint16_t length);               /*!< 发送 HID 报表 */
    bool (*store_bond_info)(const uint8_t peer_address[6]);                  /*!< 写入配对信息 */
    bool (*load_bond_info)(uint8_t peer_address[6], bool *is_bonded);        /*!< 读出配对信息 */
    bool (*clear_bond_info)(void);                                           /*!< 清除配对信息 */
    bool (*notify_battery)(uint8_t percent);                                 /*!< 上报电量 */
} link_dongle_backend_t;

/* ------------------------------ 链路上下文 ------------------------------ */

/**
  * @brief  无线链路上下文：状态机、待发队列与持久化标志的唯一归属地。
  */
typedef struct {
    device_state_t *device;                     /*!< 指向共享的设备状态 */
    const hal_context_t *hal;                   /*!< 指向 HAL 函数表 */
    const link_ble_backend_t *ble;              /*!< 指向 BLE 模组后端操作表 */
    const link_dongle_backend_t *dongle;        /*!< 指向接收器后端操作表 */
        /*
     * 每通道的地址代数：广播地址 byte4 = 0x10 + addr_gen，
     * 因此重新配对广播的是主控从未绑过的 MAC，
     * 而回连重复的是上次配对成功时用的 MAC。
     */
    uint8_t addr_gen[LINK_CHANNEL_COUNT];
    uint8_t active_conidx;              /*!< 当前活动连接索引，无连接时为无效值 */
    uint16_t tx_credit;                 /*!< 当前可用的发送信用额度 */
    bool is_initialized;                /*!< 上下文已完成初始化 */

    /* 持久化标志与延迟动作（对应旧版 g_sys.need_save_idx / need_reset）。 */
    bool need_save_config;              /*!< 需要把配置写回 Flash */
    bool need_reset;                    /*!< 需要在当前动作结束后软复位 */
    bool reset_announced;               /*!< 已进入复位预告期：非 RESET 命令一律拒绝 */
    uint32_t reset_at_ms;               /*!< 预告期结束、允许软复位的时刻，单位 ms */
    uint8_t save_fail_count;            /*!< 连续写 Flash 失败次数，用于退避 */
    uint32_t conn_param_update_at_ms;   /*!< 计划发起连接参数更新的时刻，单位 ms */

        /*
     * 广播加固（BLE 回连）：
     *   adv_start_pending —— 深睡唤醒后先让协议栈沉降一小会儿再开广播；
     *   adv_undirect      —— 定向广播迟迟没人应答时换成带名称的普通广播；
     *   last_adv_retry_ms —— 广播请求被拒绝／意外停下时的兜底重试节拍。
     */
    bool adv_start_pending;             /*!< 广播已排队，等沉降时间到再开 */
    uint32_t adv_start_at_ms;           /*!< 计划开启广播的时刻，单位 ms */
    bool adv_undirect;                  /*!< 需要把定向广播降级为普通广播 */
    uint32_t adv_undirect_at_ms;        /*!< 计划降级广播的时刻，单位 ms */
    uint32_t last_adv_retry_ms;         /*!< 上一次兜底重试广播的时刻，单位 ms */

        /*
     * 有界的待发 HID 队列：链路忙或发送信用耗尽时报告先排队，
     * 在连接成功／发送完成时再冲出去。
     */
    link_pending_report_t pending[LINK_PENDING_REPORT_DEPTH];  /*!< 待发报表环形队列 */
    uint8_t pending_head;               /*!< 队列头下标 */
    uint8_t pending_count;              /*!< 队列中待发条数 */

        /*
     * 由主控授权的一次性电量上报。
     * RF 不会自己产生周期性的电量上报。
     */
    uint8_t pending_battery_percent;    /*!< 待上报的电量百分比 */
    bool battery_report_pending;        /*!< 有待上报的电量 */
    bool ble_battery_report_enabled;    /*!< 是否允许 BLE 侧周期上报电量 */
    bool factory_reset_pending;         /*!< 已排队恢复出厂设置 */
    bool is_link_encrypted;             /*!< 当前链路是否已加密 */
    protocol_v2_frame_t usb_config_frame;   /*!< 待同步的 USB 配置帧 */
    uint32_t usb_config_sent_ms;        /*!< USB 配置帧发出时刻，单位 ms */
    uint8_t usb_config_attempts;        /*!< USB 配置同步已尝试次数 */
    uint8_t usb_config_result;          /*!< 同步结果，0 表示成功 */
    bool usb_config_active;             /*!< 同步流程进行中 */
    bool usb_config_completed;          /*!< 同步流程已完成 */
    bool usb_config_internal;   /* 当前转发由配对后自动同步发起，不向主控发结果事件 */
    uint32_t usb_config_start_ms;       /*!< 同步流程开始时刻，单位 ms */

    /* 模组缓存的 USB 标识；配对完成且自动同步开启时下发到接收器。 */
    uint16_t usb_cfg_vid;               /*!< 缓存的 USB VID */
    uint16_t usb_cfg_pid;               /*!< 缓存的 USB PID */
    char usb_cfg_name[PROTOCOL_V2_USB_NAME_MAX + 1u];                    /*!< 缓存的 USB 产品字符串 */
    uint8_t usb_cfg_name_len;           /*!< 产品字符串长度 */
    char usb_cfg_manufacturer[PROTOCOL_V2_USB_MANUFACTURER_MAX + 1u];    /*!< 缓存的 USB 厂商字符串 */
    uint8_t usb_cfg_manufacturer_len;   /*!< 厂商字符串长度 */
    bool usb_auto_sync;                 /*!< 配对后自动同步 USB 配置的开关 */
    bool usb_sync_armed;                /*!< 同步已布防，等待配对完成 */
    bool usb_sync_done;                 /*!< 本轮同步已完成 */
    uint8_t usb_sync_step;              /*!< 同步流程所处的子步骤 */
    uint8_t usb_sync_seq;               /*!< 同步流程使用的帧序号 */

    /* 射频测试只保存在 RAM；退出后由软复位恢复完整无线状态。 */
    bool rf_test_active;                /*!< 射频测试进行中 */
    bool rf_test_reset_pending;         /*!< 已排队射频测试后的软复位 */
    uint8_t rf_test_mode;               /*!< 射频测试模式 */
    uint8_t rf_test_channel;            /*!< 射频测试信道 */
    int8_t rf_test_power_dbm;           /*!< 射频测试发射功率，单位 dBm */
    uint32_t rf_test_deadline_ms;       /*!< 测试到期时刻，到点自动停止，单位 ms */
    uint32_t rf_test_reset_at_ms;       /*!< 计划复位的时刻，单位 ms */
} link_context_t;

/**
  * @brief  初始化链路上下文，绑定设备状态、HAL 与两侧后端操作表
  * @param  ctx: 待初始化的链路上下文
  * @param  device: 共享的设备状态
  * @param  hal: HAL 函数表
  * @param  ble: BLE 模组后端操作表
  * @param  dongle: 接收器后端操作表
  * @retval None
  */
void link_context_init(link_context_t *ctx,
                       device_state_t *device,
                       const hal_context_t *hal,
                       const link_ble_backend_t *ble,
                       const link_dongle_backend_t *dongle);

#endif
