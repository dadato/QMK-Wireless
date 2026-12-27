/* 模组适配层契约（多模组支持的唯一接缝）。
 *
 * 上层（app/）、通用服务层（core/）只与这里的逻辑请求、逻辑状态打交道；
 * 命令字、载荷编码、STATUS 布局、report_id 分配都由某个模组驱动实现。
 * 编译期用 -DWB_MODULE_FR2012=1 选出唯一驱动，链接时解析 wb_module；
 * 新增模组只需增加 module/xxx/ 目录并实现同一张能力表。
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#include "wb_types.h"
#include "wb_frame.h"

/* 待发送的线上帧（由驱动填写，core 不解释其中字段）。 */
typedef struct {
    uint8_t type;
    uint8_t len;
    uint8_t payload[WB_MAX_PAYLOAD];
} wb_mod_frame_t;

/* 模式切换时对队列项的处置方式。 */
typedef enum {
    WB_TX_KEEP = 0,   /* 跨模式保留 */
    WB_TX_DROP,       /* 丢弃并计入命令丢弃 */
    WB_TX_DROP_HID,   /* 丢弃并计入 HID 丢弃 */
    WB_TX_DROP_RAW    /* 丢弃并计入 RAW 丢弃 */
} wb_tx_kind_t;

/* 入站帧的逻辑角色。 */
typedef enum {
    WB_ROLE_IGNORE = 0,
    WB_ROLE_ACK,
    WB_ROLE_STATUS,
    WB_ROLE_LED,
    WB_ROLE_RAW
} wb_frame_role_t;

typedef struct {
    const char *name;
    uint8_t max_profiles;  /* BLE 槽数上限 */
    uint8_t raw_max_len;   /* RAW 隧道单帧长度（0 表示不支持） */
    uint8_t usb_text_max;  /* 接收器 USB 字符串上限 */
    uint8_t ble_text_max;  /* BLE DIS 字符串上限 */
    bool    has_2g4;
    bool    has_battery;
    bool    has_deep_sleep;

    /* 逻辑请求 → 线上帧；false 表示该模组不支持此请求。 */
    bool (*build)(wb_req_t req, const uint8_t *arg, uint8_t arglen, wb_mod_frame_t *out);
    bool (*build_hid)(wb_hid_t kind, const uint8_t *data, uint8_t len, wb_mod_frame_t *out);
    bool (*build_raw)(const uint8_t *data, uint8_t len, wb_mod_frame_t *out);
    /* 兼容旧命令通道：直接给定本模组命令字。 */
    bool (*build_cmd)(uint8_t cmd, const uint8_t *data, uint8_t len, wb_mod_frame_t *out);

    wb_frame_role_t (*role)(const wb_frame_t *f);
    bool (*parse_ack)(const wb_frame_t *f, uint8_t *for_type, uint8_t *for_seq, uint8_t *status);
    bool (*parse_status)(const wb_frame_t *f, wb_mod_state_t *st);
    uint8_t (*parse_led)(const wb_frame_t *f, bool *ok);
    wb_tx_kind_t (*classify)(uint8_t type, const uint8_t *payload, uint8_t len);
    uint8_t (*hid_rid)(wb_hid_t kind);
} wb_module_t;

/* 由编译期选中的模组驱动提供。 */
extern const wb_module_t wb_module;
