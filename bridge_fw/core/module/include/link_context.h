#ifndef LINK_CONTEXT_H
#define LINK_CONTEXT_H

#include "common_types.h"
#include "device_state.h"
#include "hal_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LINK_CHANNEL_COUNT 3u
#define LINK_BOND_SLOT_COUNT 4u
#define LINK_TX_CREDIT_DEFAULT 8u
#define LINK_PENDING_REPORT_DEPTH 16u
#define LINK_PENDING_REPORT_DATA_MAX 74u

typedef struct {
    uint8_t report_id;
    uint8_t length;
    uint8_t data[LINK_PENDING_REPORT_DATA_MAX];
} link_pending_report_t;

typedef enum {
    LINK_GAP_EVT_ADVERTISING_END = 0,
    LINK_GAP_EVT_CONNECTED,
    LINK_GAP_EVT_DISCONNECTED,
    LINK_GAP_EVT_ENCRYPTED,
    LINK_GAP_EVT_MTU_UPDATED,
    LINK_GAP_EVT_PARAM_UPDATED,
    LINK_GAP_EVT_PARAM_REJECTED,
} link_gap_event_id_t;

typedef struct {
    link_gap_event_id_t id;
    uint8_t conidx;
    uint8_t status;
    uint8_t reason;
    uint8_t peer_addr_type;
    const uint8_t *peer_address;
} link_gap_event_t;

typedef struct {
    bool (*init)(void);
    bool (*set_running_address)(const uint8_t address[6]);
        /*
     * is_directed 与 is_pairing 两个标志完整描述了广播类型。
     * duration 是 SDK 的广播时长（0 = 一直广播到被停止）。
     */
    bool (*start_advertising)(bool is_directed, bool is_pairing, uint16_t duration);
    bool (*stop_advertising)(void);
    bool (*disconnect)(uint8_t conidx);
    bool (*send_report)(uint8_t report_id, const uint8_t *data, uint16_t length);
    bool (*delete_all_bonds)(void);
    bool (*update_connection_params)(uint8_t conidx, uint16_t interval,
                                     uint16_t latency, uint16_t timeout);
    bool (*set_latency_enabled)(uint8_t conidx, bool is_enabled);
    bool (*request_mtu_exchange)(uint8_t conidx);
    bool (*notify_battery)(uint8_t percent);
        /*
     * 设置蓝牙名称里的产品部分。通道后缀和 flash 副本由后端自己管；
     * length 传 0 表示恢复出厂默认。
     * 调用方负责停/重开广播，让新名字无需重启就出现在空中。
     */
    bool (*set_device_name)(const char *name, uint8_t length);
    bool (*save_peer)(const uint8_t address[6], uint8_t addr_type);
} link_ble_backend_t;

typedef struct {
    bool (*init)(void);
    bool (*start_advertising)(bool is_directed, bool is_pairing, uint16_t duration);
    bool (*stop_advertising)(void);
    /* D-06：连接成功后取消定向广播的重试定时器。 */
    bool (*on_connected)(void);
    bool (*disconnect)(uint8_t conidx);
    bool (*send_report)(const uint8_t *data, uint16_t length);
    bool (*store_bond_info)(const uint8_t peer_address[6]);
    bool (*load_bond_info)(uint8_t peer_address[6], bool *is_bonded);
    bool (*clear_bond_info)(void);
    bool (*notify_battery)(uint8_t percent);
} link_dongle_backend_t;

typedef struct {
    device_state_t *device;
    const hal_context_t *hal;
    const link_ble_backend_t *ble;
    const link_dongle_backend_t *dongle;
        /*
     * 每通道的地址代数：广播地址 byte4 = 0x10 + addr_gen，
     * 因此重新配对广播的是主控从未绑过的 MAC，
     * 而回连重复的是上次配对成功时用的 MAC。
     */
    uint8_t addr_gen[LINK_CHANNEL_COUNT];
    uint8_t active_conidx;
    uint16_t tx_credit;
    bool is_initialized;

    /* 持久化标志与延迟动作（对应旧版 g_sys.need_save_idx / need_reset）。 */
    bool need_save_config;
    bool need_reset;
    uint8_t save_fail_count;
    uint32_t conn_param_update_at_ms;

        /*
     * 广播加固（BLE 回连）：
     *   adv_start_pending —— 深睡唤醒后先让协议栈沉降一小会儿再开广播；
     *   adv_undirect      —— 定向广播迟迟没人应答时换成带名称的普通广播；
     *   last_adv_retry_ms —— 广播请求被拒绝／意外停下时的兜底重试节拍。
     */
    bool adv_start_pending;
    uint32_t adv_start_at_ms;
    bool adv_undirect;
    uint32_t adv_undirect_at_ms;
    uint32_t last_adv_retry_ms;

        /*
     * 有界的待发 HID 队列：链路忙或发送信用耗尽时报告先排队，
     * 在连接成功／发送完成时再冲出去。
     */
    link_pending_report_t pending[LINK_PENDING_REPORT_DEPTH];
    uint8_t pending_head;
    uint8_t pending_count;

        /*
     * 由主控授权的一次性电量上报。
     * RF 不会自己产生周期性的电量上报。
     */
    uint8_t pending_battery_percent;
    bool battery_report_pending;
    bool ble_battery_report_enabled;
    bool factory_reset_pending;
    bool is_link_encrypted;
    protocol_v2_frame_t usb_config_frame;
    uint32_t usb_config_sent_ms;
    uint8_t usb_config_attempts;
    uint8_t usb_config_result;
    bool usb_config_active;
    bool usb_config_completed;
    bool usb_config_internal;   /* 当前转发由配对后自动同步发起，不向主控发结果事件 */
    uint32_t usb_config_start_ms;

    /* 模组缓存的 USB 标识；配对完成且自动同步开启时下发到接收器。 */
    uint16_t usb_cfg_vid;
    uint16_t usb_cfg_pid;
    char usb_cfg_name[PROTOCOL_V2_USB_NAME_MAX + 1u];
    uint8_t usb_cfg_name_len;
    char usb_cfg_manufacturer[PROTOCOL_V2_USB_MANUFACTURER_MAX + 1u];
    uint8_t usb_cfg_manufacturer_len;
    bool usb_auto_sync;
    bool usb_sync_armed;
    bool usb_sync_done;
    uint8_t usb_sync_step;
    uint8_t usb_sync_seq;

    /* 射频测试只保存在 RAM；退出后由软复位恢复完整无线状态。 */
    bool rf_test_active;
    bool rf_test_reset_pending;
    uint8_t rf_test_mode;
    uint8_t rf_test_channel;
    int8_t rf_test_power_dbm;
    uint32_t rf_test_deadline_ms;
    uint32_t rf_test_reset_at_ms;
} link_context_t;

void link_context_init(link_context_t *ctx,
                       device_state_t *device,
                       const hal_context_t *hal,
                       const link_ble_backend_t *ble,
                       const link_dongle_backend_t *dongle);

#endif
