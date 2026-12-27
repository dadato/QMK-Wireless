/* FR2012 模组能力表实例。
 *
 * 该文件是 FR2012 的唯一入口：core 通过 wb_module 调用到这里。
 * 新增模组时复制本目录并替换实现，再在构建配置里改选中的实例。
 */
#include "wb_module.h"
#include "wb_fr2012.h"

bool wb_fr2012_build(wb_req_t req, const uint8_t *arg, uint8_t arglen, wb_mod_frame_t *out);
bool wb_fr2012_build_hid(wb_hid_t kind, const uint8_t *data, uint8_t len, wb_mod_frame_t *out);
bool wb_fr2012_build_raw(const uint8_t *data, uint8_t len, wb_mod_frame_t *out);
bool wb_fr2012_build_cmd(uint8_t cmd, const uint8_t *data, uint8_t len, wb_mod_frame_t *out);
wb_frame_role_t wb_fr2012_role(const wb_frame_t *f);
bool wb_fr2012_parse_ack(const wb_frame_t *f, uint8_t *for_type, uint8_t *for_seq, uint8_t *status);
bool wb_fr2012_parse_status(const wb_frame_t *f, wb_mod_state_t *st);
uint8_t wb_fr2012_parse_led(const wb_frame_t *f, bool *ok);

/* 模式切换时必须丢弃的旧链路控制命令。 */
static wb_tx_kind_t fr2012_classify(uint8_t type, const uint8_t *payload, uint8_t len) {
    if (type == WB_TYPE_HID) { return WB_TX_DROP_HID; }
    if (type == WB_TYPE_RAW) { return WB_TX_DROP_RAW; }
    if (type == WB_TYPE_COMMAND && len >= 2u) {
        switch (payload[0]) {
            case WB_CMD_SET_MODE:
            case WB_CMD_SET_CHANNEL:
            case WB_CMD_RECONNECT:
            case WB_CMD_PAIR:
            case WB_CMD_CLEAR:
            case WB_CMD_OFFLINE:
                return WB_TX_DROP;
            default:
                break;
        }
    }
    return WB_TX_KEEP;
}

static uint8_t fr2012_hid_rid(wb_hid_t kind) {
    switch (kind) {
        case WB_HID_KEYBOARD: return WB_RID_KEYBOARD;
        case WB_HID_NKRO: return WB_RID_NKRO;
        case WB_HID_MOUSE: return WB_RID_MOUSE;
        case WB_HID_CONSUMER: return WB_RID_CONSUMER;
        case WB_HID_SYSTEM: return WB_RID_SYSTEM;
        default: return 0u;
    }
}

const wb_module_t wb_module = {
    .name = "fr2012",
    .max_profiles = 3u,
    .raw_max_len = WB_TUNNEL_MAX_LEN,
    .usb_text_max = WB_USB_NAME_MAX,
    .ble_text_max = WB_BLE_TEXT_MAX,
    .has_2g4 = true,
    .has_battery = true,
    .has_deep_sleep = true,
    .build = wb_fr2012_build,
    .build_hid = wb_fr2012_build_hid,
    .build_raw = wb_fr2012_build_raw,
    .build_cmd = wb_fr2012_build_cmd,
    .role = wb_fr2012_role,
    .parse_ack = wb_fr2012_parse_ack,
    .parse_status = wb_fr2012_parse_status,
    .parse_led = wb_fr2012_parse_led,
    .classify = fr2012_classify,
    .hid_rid = fr2012_hid_rid,
};
