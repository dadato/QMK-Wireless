/* UART v3纯帧编解码。 */
#include "wb_proto.h"
#include <string.h>

uint32_t wb_crc32(const uint8_t *data, uint16_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (uint16_t i = 0u; i < len; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0u; bit < 8u; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

uint16_t wb_encode(uint8_t *out, uint16_t cap, uint8_t type, uint8_t seq,
                   const uint8_t payload[], uint8_t len) {
    uint16_t total = WB_FRAME_OVERHEAD + len;
    if (!out || len > WB_MAX_PAYLOAD || cap < total || (len && !payload) ||
        type < WB_TYPE_STATUS || type > WB_TYPE_MAX) {
        return 0u;
    }
    out[0] = WB_SOF0;
    out[1] = WB_SOF1;
    out[2] = WB_VERSION;
    out[3] = type;
    out[4] = seq;
    out[5] = len;
    if (len) {
        memcpy(&out[6], payload, len);
    }
    uint32_t crc = wb_crc32(&out[2], WB_HDR_LEN + len);
    for (uint8_t i = 0u; i < WB_CRC_LEN; ++i) {
        out[6u + len + i] = (uint8_t)(crc >> (8u * i));
    }
    return total;
}

static uint8_t s_rx_buf[WB_FRAME_MAX];
static uint8_t s_rx_idx;
static uint8_t s_seq;
static uint32_t s_rx_last_ms;

void wb_rx_reset(void) { s_rx_idx = 0u; }
uint8_t wb_seq_peek(void) { return s_seq; }
uint8_t wb_seq_next(void) { return ++s_seq; }

bool wb_rx_byte(uint8_t b, wb_frame_t *out) {
    uint32_t now = wb_now_ms();
    if (s_rx_idx && (uint32_t)(now - s_rx_last_ms) > 20u) {
        wb_rx_reset();
    }
    s_rx_last_ms = now;
    s_rx_buf[s_rx_idx++] = b;
    while (s_rx_idx) {
        bool bad = s_rx_buf[0] != WB_SOF0 ||
                   (s_rx_idx > 1u && s_rx_buf[1] != WB_SOF1) ||
                   (s_rx_idx > 2u && s_rx_buf[2] != WB_VERSION) ||
                   (s_rx_idx > 3u && (s_rx_buf[3] < WB_TYPE_STATUS || s_rx_buf[3] > WB_TYPE_MAX)) ||
                   (s_rx_idx > 5u && s_rx_buf[5] > WB_MAX_PAYLOAD);
        if (!bad) {
            if (s_rx_idx < 6u || s_rx_idx < WB_FRAME_OVERHEAD + s_rx_buf[5]) {
                return false;
            }
            uint8_t len = s_rx_buf[5];
            uint8_t total = WB_FRAME_OVERHEAD + len;
            uint32_t received = 0u;
            for (uint8_t i = 0u; i < WB_CRC_LEN; ++i) {
                received |= (uint32_t)s_rx_buf[6u + len + i] << (8u * i);
            }
            if (received == wb_crc32(&s_rx_buf[2], WB_HDR_LEN + len)) {
                if (out) {
                    out->type = s_rx_buf[3];
                    out->seq = s_rx_buf[4];
                    out->len = len;
                    memcpy(out->payload, &s_rx_buf[6], len);
                }
                s_rx_idx -= total;
                memmove(s_rx_buf, &s_rx_buf[total], s_rx_idx);
                return true;
            }
        }
        /* 错帧逐字节重扫，保留其中可能存在的下一帧头。 */
        --s_rx_idx;
        memmove(s_rx_buf, &s_rx_buf[1], s_rx_idx);
    }
    return false;
}
