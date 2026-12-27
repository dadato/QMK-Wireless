/* FR2012 模组：入站帧 → 逻辑状态。 */
#include "wb_module.h"
#include "wb_fr2012.h"

wb_frame_role_t wb_fr2012_role(const wb_frame_t *f) {
    switch (f->type) {
        case WB_TYPE_ACK: return WB_ROLE_ACK;
        case WB_TYPE_STATUS: return WB_ROLE_STATUS;
        case WB_TYPE_LED: return WB_ROLE_LED;
        case WB_TYPE_RAW: return WB_ROLE_RAW;
        default: return WB_ROLE_IGNORE; /* EVENT/GPIO 不解释为命令回复 */
    }
}

bool wb_fr2012_parse_ack(const wb_frame_t *f, uint8_t *for_type, uint8_t *for_seq, uint8_t *status) {
    if (f->len != 3u) { return false; }
    if (for_type) { *for_type = f->payload[0]; }
    if (for_seq) { *for_seq = f->payload[1]; }
    if (status) { *status = f->payload[2]; }
    return true;
}

/* STATUS 依次为模式、通道、连接、LED、电量、state、intent、tag。
 * 不根据 STATUS 切换 QMK 主机驱动，后三字段保持协议原值。 */
bool wb_fr2012_parse_status(const wb_frame_t *f, wb_mod_state_t *st) {
    if (f->len != WB_STATUS_LEN || f->payload[0] > WB_WIRE_MODE_USB || f->payload[1] > 2u) {
        return false;
    }
    st->mode = f->payload[0] == WB_WIRE_MODE_USB ? WB_MODE_USB
               : f->payload[0] == WB_WIRE_MODE_BLE ? WB_MODE_BLE : WB_MODE_2G4;
    st->link = f->payload[2] == WB_LINK_CONNECTED ? 1u : 0u;
    st->profile = (uint8_t)(f->payload[1] + 1u);
    st->led = f->payload[3];
    st->batt_pct = f->payload[4];
    st->state = f->payload[5];
    st->intent = f->payload[6];
    st->tag = f->payload[7];
    return true;
}

uint8_t wb_fr2012_parse_led(const wb_frame_t *f, bool *ok) {
    if (f->len != 1u) {
        if (ok) { *ok = false; }
        return 0u;
    }
    if (ok) { *ok = true; }
    return f->payload[0];
}
