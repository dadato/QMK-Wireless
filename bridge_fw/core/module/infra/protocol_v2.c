#include "protocol_v2.h"

#include <string.h>

#include "v2_debug.h"

#define PROTOCOL_V2_CRC_POLY 0xEDB88320u

static void put_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
}

static uint16_t get_le16(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
}

/*
 * CRC-8 走一步，多项式 0x07。
 * 单独拆出来是为了让 protocol_v2_profile_tag() 读起来就是一个循环。
 */
static uint8_t profile_tag_crc8(uint8_t crc, uint8_t value)
{
    uint8_t bit;

    crc ^= value;
    for (bit = 0u; bit < 8u; ++bit) {
        crc = (crc & 0x80u) ? (uint8_t)((uint8_t)(crc << 1) ^ 0x07u)
                            : (uint8_t)(crc << 1);
    }
    return crc;
}

uint32_t protocol_v2_crc32(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;

    for (i = 0; i < length; ++i) {
        uint32_t bit;
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8u; ++bit) {
            uint32_t mask = 0u - (crc & 1u);
            crc = (crc >> 1) ^ (PROTOCOL_V2_CRC_POLY & mask);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

uint8_t protocol_v2_profile_tag(const uint8_t *entries, uint8_t count)
{
        /*
     * CRC-8，多项式 0x07，种子 0xA5。刻意逐位算：
     * 它每秒最多跑几次，保持不查表、无分支
     * 才能让两份实现（主控/RF）一眼能确认完全一致。
     */
    uint8_t crc = 0xA5u;
    uint8_t bytes = count * PROTOCOL_V2_PIN_ENTRY_BYTES;
    uint8_t i;

    crc = profile_tag_crc8(crc, count);
    if (entries == NULL) {
        return crc;
    }
    for (i = 0u; i < bytes; ++i) {
        crc = profile_tag_crc8(crc, entries[i]);
    }
    return crc;
}

void protocol_v2_decoder_init(protocol_v2_decoder_t *decoder)
{
    if (decoder != NULL) {
        memset(decoder, 0, sizeof(*decoder));
        decoder->state = PROTOCOL_V2_RX_WAIT_SOF0;
    }
}

void protocol_v2_decoder_reset(protocol_v2_decoder_t *decoder)
{
    memset(decoder, 0, sizeof(*decoder));
    decoder->state = PROTOCOL_V2_RX_WAIT_SOF0;
}

static bool protocol_v2_is_known_type(uint8_t type)
{
    return type >= PROTOCOL_V2_TYPE_STATUS && type <= PROTOCOL_V2_TYPE_HOST_POWER;
}

protocol_v2_error_t protocol_v2_validate_command(const protocol_v2_frame_t *frame)
{
    uint8_t len;
    uint8_t i;

    if (frame == NULL || frame->type != PROTOCOL_V2_TYPE_COMMAND ||
        frame->payload_len < 2u || frame->payload_len > PROTOCOL_V2_MAX_PAYLOAD) {
        return PROTOCOL_V2_ERR_BAD_LENGTH;
    }
    len = frame->payload[1];
    if ((uint16_t)frame->payload_len != (uint16_t)(2u + len)) {
        return PROTOCOL_V2_ERR_BAD_LENGTH;
    }
    switch ((protocol_v2_command_id_t)frame->payload[0]) {
    case PROTOCOL_V2_CMD_SET_MODE:
    case PROTOCOL_V2_CMD_SET_CHANNEL:
    case PROTOCOL_V2_CMD_SET_OFFLINE:
    case PROTOCOL_V2_CMD_SET_BATTERY_SOURCE:
    case PROTOCOL_V2_CMD_SET_BLE_BATTERY_REPORT:
        return len == 1u ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_SET_USB_IDS:
    case PROTOCOL_V2_CMD_SET_BLE_IDS:
    case PROTOCOL_V2_CMD_CONFIG_BATTERY_SAMPLE:
        return len == 4u ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_RF_TEST_START:
        return len == 5u ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_SET_BATTERY_STATUS:
        return len == 2u ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_ENTER_BOOT:
    case PROTOCOL_V2_CMD_RECONNECT:
    case PROTOCOL_V2_CMD_PAIR:
    case PROTOCOL_V2_CMD_CLEAR_BONDING:
    case PROTOCOL_V2_CMD_SLEEP:
    case PROTOCOL_V2_CMD_RESET:
    case PROTOCOL_V2_CMD_GET_STATUS:
    case PROTOCOL_V2_CMD_COMMIT_PIN_CONFIG:
    case PROTOCOL_V2_CMD_RESET_PIN_CONFIG:
    case PROTOCOL_V2_CMD_GET_PIN_STATE:
    case PROTOCOL_V2_CMD_GET_BATTERY_VOLTAGE:
    case PROTOCOL_V2_CMD_RF_TEST_STOP:
    case PROTOCOL_V2_CMD_RF_TEST_GET_STATUS:
    case PROTOCOL_V2_CMD_GET_BUILD_TIME:
    case PROTOCOL_V2_CMD_FACTORY_RESET:
    case PROTOCOL_V2_CMD_DEEP_SLEEP:
        return len == 0u ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_SET_USB_NAME:
        if (len == 0u || len > PROTOCOL_V2_USB_NAME_MAX) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        for (i = 0u; i < len; ++i) {
            if (frame->payload[2u + i] < 0x20u || frame->payload[2u + i] > 0x7Eu) {
                return PROTOCOL_V2_ERR_BAD_LENGTH;
            }
        }
        return PROTOCOL_V2_ERR_OK;
    case PROTOCOL_V2_CMD_SET_USB_MANUFACTURER:
        if (len == 0u || len > PROTOCOL_V2_USB_MANUFACTURER_MAX) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        for (i = 0u; i < len; ++i) {
            if (frame->payload[2u + i] < 0x20u || frame->payload[2u + i] > 0x7Eu) {
                return PROTOCOL_V2_ERR_BAD_LENGTH;
            }
        }
        return PROTOCOL_V2_ERR_OK;
    case PROTOCOL_V2_CMD_SET_USB_AUTO_SYNC:
        return (len == 1u && frame->payload[2] <= 1u)
             ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    case PROTOCOL_V2_CMD_SET_BLE_NAME:
        if (len > PROTOCOL_V2_BLE_NAME_MAX) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        for (i = 0u; i < len; ++i) {
            if (frame->payload[2u + i] < 0x20u || frame->payload[2u + i] > 0x7Eu) {
                return PROTOCOL_V2_ERR_BAD_LENGTH;
            }
        }
        return PROTOCOL_V2_ERR_OK;
    case PROTOCOL_V2_CMD_SET_BLE_MANUFACTURER:
        if (len > PROTOCOL_V2_BLE_MANUFACTURER_MAX) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        for (i = 0u; i < len; ++i) {
            if (frame->payload[2u + i] < 0x20u || frame->payload[2u + i] > 0x7Eu) {
                return PROTOCOL_V2_ERR_BAD_LENGTH;
            }
        }
        return PROTOCOL_V2_ERR_OK;
    case PROTOCOL_V2_CMD_SET_BLE_PRODUCT_NAME:
        if (len > PROTOCOL_V2_BLE_PRODUCT_NAME_MAX) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        for (i = 0u; i < len; ++i) {
            if (frame->payload[2u + i] < 0x20u || frame->payload[2u + i] > 0x7Eu) {
                return PROTOCOL_V2_ERR_BAD_LENGTH;
            }
        }
        return PROTOCOL_V2_ERR_OK;
    case PROTOCOL_V2_CMD_SET_PIN_CONFIG:
        return len > 0u && len % PROTOCOL_V2_PIN_ENTRY_BYTES == 0u
             ? PROTOCOL_V2_ERR_OK : PROTOCOL_V2_ERR_BAD_LENGTH;
    default:
        return PROTOCOL_V2_ERR_UNKNOWN_TYPE;
    }
}

static bool protocol_v2_payload_length_valid(const protocol_v2_frame_t *frame)
{
    switch (frame->type) {
    case PROTOCOL_V2_TYPE_STATUS:
        return frame->payload_len == 8u;
    case PROTOCOL_V2_TYPE_ACK:
        return frame->payload_len == 3u;
    case PROTOCOL_V2_TYPE_HID_INPUT:
        return frame->payload_len >= 3u && frame->payload[1] == 0u &&
               (uint16_t)frame->payload_len == (uint16_t)(3u + frame->payload[2]);
    case PROTOCOL_V2_TYPE_HID_OUTPUT:
        return frame->payload_len == 1u;
    case PROTOCOL_V2_TYPE_GPIO_STATE:
        return frame->payload_len == 8u;
    case PROTOCOL_V2_TYPE_BATTERY_VOLTAGE:
        return frame->payload_len == 12u;
    case PROTOCOL_V2_TYPE_RF_TEST_STATUS:
        return frame->payload_len == 9u;
    case PROTOCOL_V2_TYPE_BUILD_TIME:
        return frame->payload_len == 8u;
    case PROTOCOL_V2_TYPE_HOST_POWER:
        return frame->payload_len == 1u;
    case PROTOCOL_V2_TYPE_RAW:
        return frame->payload_len == PROTOCOL_V2_RAW_SIZE;
    default:
        return true;
    }
}

protocol_v2_decode_result_t protocol_v2_decoder_feed(protocol_v2_decoder_t *decoder,
                                                     uint8_t byte,
                                                     protocol_v2_frame_t *out_frame)
{
    protocol_v2_decode_result_t result = PROTOCOL_V2_DECODE_NEED_MORE;

    if (decoder == NULL || out_frame == NULL) {
        return result;
    }

    switch (decoder->state) {
    case PROTOCOL_V2_RX_WAIT_SOF0:
        if (byte == PROTOCOL_V2_SOF0) {
            decoder->raw[0] = byte;
            decoder->state = PROTOCOL_V2_RX_WAIT_SOF1;
        }
        break;

    case PROTOCOL_V2_RX_WAIT_SOF1:
        if (byte == PROTOCOL_V2_SOF1) {
            decoder->raw[1] = byte;
            decoder->header_received = 0;
            decoder->state = PROTOCOL_V2_RX_HEADER;
        } else if (byte != PROTOCOL_V2_SOF0) {
            protocol_v2_decoder_reset(decoder);
        }
        break;

    case PROTOCOL_V2_RX_HEADER:
        decoder->raw[2u + decoder->header_received] = byte;
        ++decoder->header_received;
        if (decoder->header_received == 4u) {
            decoder->payload_len = decoder->raw[5];
            if (decoder->raw[2] != PROTOCOL_V2_VERSION) {
                RF_V2_DBG_W("[RF][PROTO] bad version=%d type=%d len=%d\r\n",
                            (int)decoder->raw[2], (int)decoder->raw[3],
                            (int)decoder->payload_len);
                protocol_v2_decoder_reset(decoder);
                return PROTOCOL_V2_DECODE_BAD_VERSION;
            }
            if (!protocol_v2_is_known_type(decoder->raw[3])) {
                RF_V2_DBG_W("[RF][PROTO] unknown type=%d seq=%d len=%d\r\n",
                            (int)decoder->raw[3], (int)decoder->raw[4],
                            (int)decoder->payload_len);
                protocol_v2_decoder_reset(decoder);
                return PROTOCOL_V2_DECODE_UNKNOWN_TYPE;
            }
            if (decoder->payload_len > PROTOCOL_V2_MAX_PAYLOAD) {
                RF_V2_DBG_W("[RF][PROTO] bad length=%d type=%d seq=%d\r\n",
                            (int)decoder->payload_len, (int)decoder->raw[3],
                            (int)decoder->raw[4]);
                protocol_v2_decoder_reset(decoder);
                return PROTOCOL_V2_DECODE_BAD_LENGTH;
            }
            decoder->frame_len = (uint16_t)(PROTOCOL_V2_HEADER_SIZE +
                                            decoder->payload_len +
                                            PROTOCOL_V2_CRC_SIZE);
            if (decoder->payload_len == 0u) {
                decoder->crc_calculated = protocol_v2_crc32(&decoder->raw[2], 4u);
                decoder->crc_received = 0;
                decoder->state = PROTOCOL_V2_RX_CRC;
            } else {
                decoder->payload_received = 0;
                decoder->state = PROTOCOL_V2_RX_PAYLOAD;
            }
        }
        break;

    case PROTOCOL_V2_RX_PAYLOAD:
        decoder->raw[PROTOCOL_V2_HEADER_SIZE + decoder->payload_received] = byte;
        ++decoder->payload_received;
        if (decoder->payload_received == decoder->payload_len) {
            decoder->crc_calculated = protocol_v2_crc32(
                &decoder->raw[2], (size_t)(4u + decoder->payload_len));
            decoder->crc_received = 0;
            decoder->state = PROTOCOL_V2_RX_CRC;
        }
        break;

    case PROTOCOL_V2_RX_CRC:
        decoder->raw[PROTOCOL_V2_HEADER_SIZE + decoder->payload_len +
                     decoder->crc_received] = byte;
        ++decoder->crc_received;
        if (decoder->crc_received == PROTOCOL_V2_CRC_SIZE) {
            uint16_t crc_offset = (uint16_t)(PROTOCOL_V2_HEADER_SIZE + decoder->payload_len);
            uint32_t received = (uint32_t)get_le16(&decoder->raw[crc_offset]) |
                                ((uint32_t)get_le16(&decoder->raw[crc_offset + 2]) << 16);
            if (received != decoder->crc_calculated) {
                RF_V2_DBG_W("[RF][PROTO] CRC mismatch type=%d seq=%d len=%d "
                            "received=%08X calculated=%08X\r\n",
                            (int)decoder->raw[3], (int)decoder->raw[4],
                            (int)decoder->payload_len,
                            (unsigned int)received,
                            (unsigned int)decoder->crc_calculated);
                protocol_v2_decoder_reset(decoder);
                return PROTOCOL_V2_DECODE_BAD_CRC;
            }
            out_frame->type = decoder->raw[3];
            out_frame->seq = decoder->raw[4];
            out_frame->payload_len = decoder->payload_len;
            if (decoder->payload_len > 0u) {
                memcpy(out_frame->payload, &decoder->raw[PROTOCOL_V2_HEADER_SIZE],
                       decoder->payload_len);
            }
            protocol_v2_decoder_reset(decoder);
            result = protocol_v2_payload_length_valid(out_frame)
                   ? PROTOCOL_V2_DECODE_FRAME_READY : PROTOCOL_V2_DECODE_BAD_LENGTH;
        }
        break;

    default:
        protocol_v2_decoder_reset(decoder);
        break;
    }

    return result;
}

uint16_t protocol_v2_encode(const protocol_v2_frame_t *frame,
                            uint8_t *out_buffer,
                            uint16_t out_capacity)
{
    uint16_t total;
    uint32_t crc;

    if (frame == NULL || out_buffer == NULL) {
        return 0;
    }
    if (frame->payload_len > PROTOCOL_V2_MAX_PAYLOAD) {
        return 0;
    }
    if (!protocol_v2_is_known_type(frame->type) ||
        !protocol_v2_payload_length_valid(frame)) {
        return 0;
    }
    total = (uint16_t)(PROTOCOL_V2_HEADER_SIZE + frame->payload_len + PROTOCOL_V2_CRC_SIZE);
    if (out_capacity < total) {
        return 0;
    }

    out_buffer[0] = PROTOCOL_V2_SOF0;
    out_buffer[1] = PROTOCOL_V2_SOF1;
    out_buffer[2] = PROTOCOL_V2_VERSION;
    out_buffer[3] = frame->type;
    out_buffer[4] = frame->seq;
    out_buffer[5] = frame->payload_len;
    if (frame->payload_len > 0u) {
        memcpy(&out_buffer[PROTOCOL_V2_HEADER_SIZE], frame->payload, frame->payload_len);
    }
    crc = protocol_v2_crc32(&out_buffer[2], (size_t)(4u + frame->payload_len));
    put_le16(&out_buffer[PROTOCOL_V2_HEADER_SIZE + frame->payload_len], (uint16_t)(crc & 0xFFFFu));
    put_le16(&out_buffer[PROTOCOL_V2_HEADER_SIZE + frame->payload_len + 2],
             (uint16_t)((crc >> 16) & 0xFFFFu));
    return total;
}

static bool frame_init(protocol_v2_frame_t *frame, uint8_t type, uint8_t seq, uint8_t len)
{
    if (frame == NULL || len > PROTOCOL_V2_MAX_PAYLOAD) {
        return false;
    }
    memset(frame, 0, sizeof(*frame));
    frame->type = type;
    frame->seq = seq;
    frame->payload_len = len;
    return true;
}

bool protocol_v2_build_status(uint8_t seq, const protocol_v2_status_t *status,
                              protocol_v2_frame_t *out_frame)
{
    uint8_t *p;

    if (status == NULL || !frame_init(out_frame, PROTOCOL_V2_TYPE_STATUS, seq, 8u)) {
        return false;
    }
    p = out_frame->payload;
    p[0] = status->mode;
    p[1] = status->channel;
    p[2] = status->link_state;
    p[3] = status->led_mask;
    p[4] = status->battery_percent;
    p[5] = status->battery_state;
    p[6] = status->link_intent;
    p[7] = status->profile_tag;
    return true;
}

bool protocol_v2_build_hid(uint8_t seq, const protocol_v2_hid_t *hid,
                           protocol_v2_frame_t *out_frame)
{
    uint8_t len;
    uint8_t *p;

    if (hid == NULL || hid->length > (PROTOCOL_V2_MAX_PAYLOAD - 3u)) {
        return false;
    }
    len = (uint8_t)(3u + hid->length);
    if (!frame_init(out_frame, PROTOCOL_V2_TYPE_HID_INPUT, seq, len)) {
        return false;
    }
    p = out_frame->payload;
    p[0] = hid->report_id;
    p[1] = hid->flags;
    p[2] = hid->length;
    if (hid->length > 0u) {
        memcpy(&p[3], hid->data, hid->length);
    }
    return true;
}

bool protocol_v2_build_command_raw(uint8_t seq, uint8_t command_id,
                                   const uint8_t *params, uint8_t param_len,
                                   protocol_v2_frame_t *out_frame)
{
    uint8_t *p;

    if (params == NULL && param_len > 0u) {
        return false;
    }
    /* 2 + param_len 必须装得进载荷。一张板级表最大是 2 + 12*5 = 62。 */
    if ((uint16_t)(2u + param_len) > PROTOCOL_V2_MAX_PAYLOAD) {
        return false;
    }
    if (!frame_init(out_frame, PROTOCOL_V2_TYPE_COMMAND, seq,
                    (uint8_t)(2u + param_len))) {
        return false;
    }
    p = out_frame->payload;
    p[0] = command_id;
    p[1] = param_len;
    if (param_len > 0u) {
        memcpy(&p[2], params, param_len);
    }
    return true;
}

bool protocol_v2_build_command(uint8_t seq, const protocol_v2_command_t *command,
                               protocol_v2_frame_t *out_frame)
{
        /*
     * 结构体里只有 PROTOCOL_V2_PARAM_MAX 个槽位，
     * param_len 再大就会读过 command->params 的末尾。
     * 更长的参数块必须走 protocol_v2_build_command_raw()。
     * （这里原来硬编码成 8u，把每一条 9~12 字节的蓝牙名都静默拒掉了。）
     */
    if (command == NULL || command->param_len > PROTOCOL_V2_PARAM_MAX) {
        return false;
    }
    return protocol_v2_build_command_raw(seq, command->command_id,
                                         command->params, command->param_len,
                                         out_frame);
}

bool protocol_v2_build_ack(uint8_t seq, const protocol_v2_ack_t *ack,
                           protocol_v2_frame_t *out_frame)
{
    uint8_t *p;

    if (ack == NULL || !frame_init(out_frame, PROTOCOL_V2_TYPE_ACK, seq, 3u)) {
        return false;
    }
    p = out_frame->payload;
    p[0] = ack->ack_type;
    p[1] = ack->ack_seq;
    p[2] = ack->status;
    return true;
}

bool protocol_v2_build_event(uint8_t seq, const protocol_v2_event_t *event,
                             protocol_v2_frame_t *out_frame)
{
    uint8_t len;
    uint8_t *p;

    if (event == NULL || event->param_len > 8u) {
        return false;
    }
    len = (uint8_t)(2u + event->param_len);
    if (!frame_init(out_frame, PROTOCOL_V2_TYPE_EVENT, seq, len)) {
        return false;
    }
    p = out_frame->payload;
    p[0] = event->event_id;
    p[1] = event->param_len;
    if (event->param_len > 0u) {
        memcpy(&p[2], event->params, event->param_len);
    }
    return true;
}

bool protocol_v2_build_gpio_state(uint8_t seq, uint32_t levels, uint32_t valid_mask,
                                  protocol_v2_frame_t *out_frame)
{
    uint8_t *p;

    if (!frame_init(out_frame, PROTOCOL_V2_TYPE_GPIO_STATE, seq, 8u)) {
        return false;
    }
    p = out_frame->payload;
    put_le16(&p[0], (uint16_t)(levels & 0xFFFFu));
    put_le16(&p[2], (uint16_t)((levels >> 16) & 0xFFFFu));
    put_le16(&p[4], (uint16_t)(valid_mask & 0xFFFFu));
    put_le16(&p[6], (uint16_t)((valid_mask >> 16) & 0xFFFFu));
    return true;
}

bool protocol_v2_build_raw(uint8_t seq, const uint8_t *data, uint8_t len,
                           protocol_v2_frame_t *out_frame)
{
    if (data == NULL || len != PROTOCOL_V2_RAW_SIZE ||
        !frame_init(out_frame, PROTOCOL_V2_TYPE_RAW, seq, PROTOCOL_V2_RAW_SIZE)) {
        return false;
    }
    memcpy(out_frame->payload, data, PROTOCOL_V2_RAW_SIZE);
    return true;
}

bool protocol_v2_build_hid_output(uint8_t seq, uint8_t led_mask,
                                  protocol_v2_frame_t *out_frame)
{
    uint8_t *p;

    if (!frame_init(out_frame, PROTOCOL_V2_TYPE_HID_OUTPUT, seq, 1u)) {
        return false;
    }
    p = out_frame->payload;
    p[0] = led_mask;
    return true;
}
