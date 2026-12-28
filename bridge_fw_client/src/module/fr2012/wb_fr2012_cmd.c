/* FR2012 模组：逻辑请求 → 线上命令帧。 */
#include <string.h>

#include "wb_module.h"
#include "wb_fr2012.h"

static bool cmd_frame(uint8_t cmd, const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    /* 合法区间 0x31..0x3E、0x40..0x51（0x3F 保留）。 */
    bool supported = (cmd >= WB_CMD_SET_MODE && cmd <= WB_CMD_RESET_PIN) ||
                     (cmd >= WB_CMD_GET_PIN && cmd <= WB_CMD_MAX);
    if (!supported || !out || len > WB_MAX_PAYLOAD - 2u) {
        return false;
    }
    out->type = WB_TYPE_COMMAND;
    out->len = (uint8_t)(len + 2u);
    out->payload[0] = cmd;
    out->payload[1] = len;
    if (len) {
        if (!data) {
            return false;
        }
        memcpy(&out->payload[2], data, len);
    }
    return true;
}

static bool wire_of(uint8_t mode, uint8_t *wire) {
    switch (mode) {
        case WB_MODE_USB: *wire = WB_WIRE_MODE_USB; return true;
        case WB_MODE_BLE:
        case WB_MODE_BLE_PAIR: *wire = WB_WIRE_MODE_BLE; return true;
        case WB_MODE_2G4:
        case WB_MODE_2G4_PAIR: *wire = WB_WIRE_MODE_2G4; return true;
        default: return false;
    }
}

bool wb_fr2012_build(wb_req_t req, const uint8_t *arg, uint8_t arglen, wb_mod_frame_t *out) {
    uint8_t wire = 0u;
    switch (req) {
        case WB_REQ_SET_MODE:
            if (arglen < 1u || !wire_of(arg[0], &wire)) { return false; }
            return cmd_frame(WB_CMD_SET_MODE, &wire, 1u, out);
        case WB_REQ_SET_PROFILE: {
            if (arglen < 1u || arg[0] < 1u) { return false; }
            uint8_t channel = (uint8_t)(arg[0] - 1u);
            return cmd_frame(WB_CMD_SET_CHANNEL, &channel, 1u, out);
        }
        case WB_REQ_PAIR: return cmd_frame(WB_CMD_PAIR, NULL, 0u, out);
        case WB_REQ_CLEAR_BOND:
            if (arglen == 0u) { return cmd_frame(WB_CMD_CLEAR, NULL, 0u, out); }
            if (arglen == 1u && arg != NULL) { return cmd_frame(WB_CMD_CLEAR, arg, 1u, out); }
            return false;
        case WB_REQ_RECONNECT: return cmd_frame(WB_CMD_RECONNECT, NULL, 0u, out);
        case WB_REQ_RESET: return cmd_frame(WB_CMD_RESET, NULL, 0u, out);
        case WB_REQ_DEEP_SLEEP: return cmd_frame(WB_CMD_DEEP_SLEEP, NULL, 0u, out);
        case WB_REQ_GET_STATUS: return cmd_frame(WB_CMD_GET_STATUS, NULL, 0u, out);
        case WB_REQ_GET_BATTERY_VOLTAGE:
            return cmd_frame(WB_CMD_GET_BATTERY_VOLTAGE, NULL, 0u, out);
        case WB_REQ_GET_BUILD_TIME: return cmd_frame(WB_CMD_GET_BUILD_TIME, NULL, 0u, out);
        case WB_REQ_OFFLINE: {
            uint8_t offline = (arglen && arg[0]) ? 1u : 0u;
            return cmd_frame(WB_CMD_OFFLINE, &offline, 1u, out);
        }
        case WB_REQ_BATTERY: {
            if (arglen < 2u) { return false; }
            uint8_t battery[2] = {arg[0], arg[1] ? 1u : 0u};
            return cmd_frame(WB_CMD_BATTERY, battery, sizeof(battery), out);
        }
        case WB_REQ_SET_USB_IDS:
            return arglen == 4u ? cmd_frame(WB_CMD_SET_USB_IDS, arg, 4u, out) : false;
        case WB_REQ_SET_USB_NAME:
            return cmd_frame(WB_CMD_SET_USB_NAME, arg, arglen, out);
        case WB_REQ_SET_USB_MANUFACTURER:
            return cmd_frame(WB_CMD_SET_USB_MANUFACTURER, arg, arglen, out);
        case WB_REQ_SET_USB_AUTO_SYNC:
            return cmd_frame(WB_CMD_SET_USB_AUTO_SYNC, arg, arglen ? 1u : 0u, out);
        case WB_REQ_BLE_BATTERY_REPORT:
            return cmd_frame(WB_CMD_SET_BLE_BATTERY_REPORT, arg, arglen ? 1u : 0u, out);
        case WB_REQ_SET_BLE_IDS:
            return arglen == 4u ? cmd_frame(WB_CMD_SET_BLE_IDS, arg, 4u, out) : false;
        case WB_REQ_SET_BLE_MANUFACTURER:
            return cmd_frame(WB_CMD_SET_BLE_MANUFACTURER, arg, arglen, out);
        case WB_REQ_SET_BLE_PRODUCT:
            return cmd_frame(WB_CMD_SET_BLE_PRODUCT_NAME, arg, arglen, out);
        case WB_REQ_SET_BLE_NAME:
            return cmd_frame(WB_CMD_BLE_NAME, arg, arglen, out);
        default: return false;
    }
}

bool wb_fr2012_build_hid(wb_hid_t kind, const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    if (!out || !data || len == 0u || len > WB_MAX_PAYLOAD - 3u) { return false; }
    out->type = WB_TYPE_HID;
    out->len = (uint8_t)(len + 3u);
    out->payload[0] = wb_module.hid_rid(kind);
    out->payload[1] = 0u;
    out->payload[2] = len;
    memcpy(&out->payload[3], data, len);
    return true;
}

bool wb_fr2012_build_raw(const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    if (!out || !data || len != WB_TUNNEL_MAX_LEN) { return false; }
    out->type = WB_TYPE_RAW;
    out->len = len;
    memcpy(out->payload, data, len);
    return true;
}

bool wb_fr2012_build_cmd(uint8_t cmd, const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    return cmd_frame(cmd, data, len, out);
}
