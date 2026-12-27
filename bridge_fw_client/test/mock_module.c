/* 假模组驱动：命令码、ACK 字段顺序、STATUS 布局、report_id 与 RAW 长度
 * 都与 FR2012 不同。它存在的唯一目的是证明“换模组不改键盘”：
 * 同一份 src/app/wb_kbd.c 链接到本驱动后仍然工作。
 */
#include <string.h>
#include "wb_module.h"

#define M_TYPE_STATUS 0x20u
#define M_TYPE_HID    0x21u
#define M_TYPE_CMD    0x22u
#define M_TYPE_ACK    0x23u
#define M_TYPE_RAW    0x27u

#define M_CMD_SET_MODE    0x81u
#define M_CMD_SET_PROFILE 0x82u
#define M_CMD_PAIR        0x83u
#define M_CMD_RESET       0x84u
#define M_CMD_OFFLINE     0x85u
#define M_CMD_GET_STATUS  0x86u

#define M_RAW_LEN 16u
#define M_RID_BASE 0x11u

static bool m_cmd(uint8_t cmd, const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    if (!out || len > WB_MAX_PAYLOAD - 2u) { return false; }
    out->type = M_TYPE_CMD;
    out->len = (uint8_t)(len + 2u);
    out->payload[0] = cmd;
    out->payload[1] = len;
    if (len) {
        if (!data) { return false; }
        memcpy(&out->payload[2], data, len);
    }
    return true;
}

static uint8_t m_wire(uint8_t mode, bool *ok) {
    *ok = true;
    switch (mode) {
        case WB_MODE_USB: return 2u;
        case WB_MODE_BLE:
        case WB_MODE_BLE_PAIR: return 0u;
        case WB_MODE_2G4:
        case WB_MODE_2G4_PAIR: return 1u;
        default: *ok = false; return 0u;
    }
}

static bool m_build(wb_req_t req, const uint8_t *arg, uint8_t arglen, wb_mod_frame_t *out) {
    bool ok = false;
    switch (req) {
        case WB_REQ_SET_MODE: {
            if (arglen < 1u) { return false; }
            uint8_t wire = m_wire(arg[0], &ok);
            return ok && m_cmd(M_CMD_SET_MODE, &wire, 1u, out);
        }
        case WB_REQ_SET_PROFILE: {
            if (arglen < 1u || arg[0] < 1u) { return false; }
            uint8_t p = (uint8_t)(arg[0] - 1u);
            return m_cmd(M_CMD_SET_PROFILE, &p, 1u, out);
        }
        case WB_REQ_PAIR: return m_cmd(M_CMD_PAIR, NULL, 0u, out);
        case WB_REQ_RESET: return m_cmd(M_CMD_RESET, NULL, 0u, out);
        case WB_REQ_GET_STATUS: return m_cmd(M_CMD_GET_STATUS, NULL, 0u, out);
        case WB_REQ_OFFLINE: {
            uint8_t v = (arglen && arg[0]) ? 1u : 0u;
            return m_cmd(M_CMD_OFFLINE, &v, 1u, out);
        }
        default: return false;
    }
}

static bool m_build_hid(wb_hid_t kind, const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    if (!out || !data || len == 0u || kind >= WB_HID_COUNT) { return false; }
    out->type = M_TYPE_HID;
    out->len = (uint8_t)(len + 2u);
    out->payload[0] = len;                /* 与 FR2012 不同：长度在前 */
    out->payload[1] = (uint8_t)(M_RID_BASE + kind);
    memcpy(&out->payload[2], data, len);
    return true;
}

static bool m_build_raw(const uint8_t *data, uint8_t len, wb_mod_frame_t *out) {
    if (!out || !data || len != M_RAW_LEN) { return false; }
    out->type = M_TYPE_RAW;
    out->len = len;
    memcpy(out->payload, data, len);
    return true;
}

static wb_frame_role_t m_role(const wb_frame_t *f) {
    switch (f->type) {
        case M_TYPE_ACK: return WB_ROLE_ACK;
        case M_TYPE_STATUS: return WB_ROLE_STATUS;
        case M_TYPE_RAW: return WB_ROLE_RAW;
        default: return WB_ROLE_IGNORE;
    }
}

/* 与 FR2012 不同：ACK 顺序是 {status, type, seq}。 */
static bool m_parse_ack(const wb_frame_t *f, uint8_t *for_type, uint8_t *for_seq, uint8_t *status) {
    if (f->len != 3u) { return false; }
    if (status) { *status = f->payload[0]; }
    if (for_type) { *for_type = f->payload[1]; }
    if (for_seq) { *for_seq = f->payload[2]; }
    return true;
}

/* 与 FR2012 不同：4 字节 {wire, profile0, link, batt}。 */
static bool m_parse_status(const wb_frame_t *f, wb_mod_state_t *st) {
    if (f->len != 4u) { return false; }
    st->mode = f->payload[0] == 2u ? WB_MODE_USB
               : f->payload[0] == 0u ? WB_MODE_BLE : WB_MODE_2G4;
    st->profile = (uint8_t)(f->payload[1] + 1u);
    st->link = f->payload[2] ? 1u : 0u;
    st->batt_pct = f->payload[3];
    return true;
}

static uint8_t m_parse_led(const wb_frame_t *f, bool *ok) {
    (void)f;
    if (ok) { *ok = false; } /* 本模组无 LED 上报 */
    return 0u;
}

/* 与 FR2012 不同：所有控制命令跨模式保留，不按命令字丢弃。 */
static wb_tx_kind_t m_classify(uint8_t type, const uint8_t *payload, uint8_t len) {
    (void)payload;
    (void)len;
    if (type == M_TYPE_HID) { return WB_TX_DROP_HID; }
    if (type == M_TYPE_RAW) { return WB_TX_DROP_RAW; }
    return WB_TX_KEEP;
}

static uint8_t m_hid_rid(wb_hid_t kind) {
    return kind < WB_HID_COUNT ? (uint8_t)(M_RID_BASE + kind) : 0u;
}

const wb_module_t wb_module = {
    .name = "mock",
    .max_profiles = 4u,
    .raw_max_len = M_RAW_LEN,
    .usb_text_max = 20u,
    .ble_text_max = 20u,
    .has_2g4 = true,
    .has_battery = true,
    .has_deep_sleep = false,
    .build = m_build,
    .build_hid = m_build_hid,
    .build_raw = m_build_raw,
    .build_cmd = m_cmd,
    .role = m_role,
    .parse_ack = m_parse_ack,
    .parse_status = m_parse_status,
    .parse_led = m_parse_led,
    .classify = m_classify,
    .hid_rid = m_hid_rid,
};
