/**
  ******************************************************************************
  * @file    protocol_v2.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘与主控之间的 V2 二进制帧协议编解码实现。
  *          提供逐字节增量解码器、帧结构校验、CRC 计算与各类帧的构造接口。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组基础设施层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "protocol_v2.h"

#include <string.h>

#include "v2_debug.h"

/* CRC-32 反射多项式，按位计算时用于逐位折叠。 */
#define PROTOCOL_V2_CRC_POLY 0xEDB88320u

/* ------------------------------ 字节序小工具 ------------------------------ */

/**
  * @fn      put_le16
  * @brief   把一个 16 位数值按小端序写入两字节缓冲。
  * @param   dst: 目标缓冲，至少 2 字节
  * @param   value: 待写入的数值
  * @retval  None
  * @note    协议线上格式统一为小端，避免两端主机字节序差异。
  */
static void put_le16(uint8_t *dst, uint16_t value)
{
    dst[0] = (uint8_t)(value & 0xFFu);
    dst[1] = (uint8_t)((value >> 8) & 0xFFu);
}

/**
  * @fn      get_le16
  * @brief   从两字节缓冲按小端序取出一个 16 位数值。
  * @param   src: 源缓冲，至少 2 字节
  * @retval  取出的 16 位数值
  */
static uint16_t get_le16(const uint8_t *src)
{
    return (uint16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
}

/* ------------------------------ CRC 计算 ------------------------------ */

/**
  * @fn      profile_tag_crc8
  * @brief   以多项式 0x07 推进一次 CRC-8 运算，处理一个字节。
  * @param   crc: 当前 CRC 值（首次调用时传种子）
  * @param   value: 待并入的字节
  * @retval  推进后的 CRC 值
  * @note    单独拆出来是为了让 protocol_v2_profile_tag() 读起来就是一个循环。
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

/**
  * @fn      protocol_v2_crc32
  * @brief   计算标准 CRC-32（反射多项式 0xEDB88320，初值与结果均异或 0xFFFFFFFF）。
  * @param   data: 待校验数据起始地址
  * @param   length: 待校验字节数
  * @retval  32 位校验值
  * @note    逐位实现、不查表，节省 flash 且与主控侧实现逐位对齐，便于人工比对。
  */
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

/**
  * @fn      protocol_v2_profile_tag
  * @brief   由板级引脚表条目计算 8 位 profile 标签，用于主控快速识别当前配置。
  * @param   entries: 引脚表原始字节序列，每项 PROTOCOL_V2_PIN_ENTRY_BYTES 字节
  * @param   count: 条目数量
  * @retval  8 位 profile 标签
  * @note    CRC-8，多项式 0x07，种子 0xA5。刻意逐位算：它每秒最多跑几次，
  *          保持不查表、无分支，才能让两份实现（主控/RF）一眼能确认完全一致。
  *          entries 为 NULL 时只把条目数并入 CRC 后返回。
  */
uint8_t protocol_v2_profile_tag(const uint8_t *entries, uint8_t count)
{
    /*
     * 先并入条目数，再逐字节并入表内容。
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

/* ------------------------------ 解码器状态机 ------------------------------ */

/**
  * @fn      protocol_v2_decoder_init
  * @brief   把解码器清空并置为等待首字节（SOF0）的初始状态。
  * @param   decoder: 待初始化的解码器
  * @retval  None
  */
void protocol_v2_decoder_init(protocol_v2_decoder_t *decoder)
{
    if (decoder != NULL) {
        memset(decoder, 0, sizeof(*decoder));
        decoder->state = PROTOCOL_V2_RX_WAIT_SOF0;
    }
}

/**
  * @fn      protocol_v2_decoder_reset
  * @brief   丢弃当前半截帧并回到等待 SOF0 的状态。
  * @param   decoder: 目标解码器
  * @retval  None
  * @note    用于运行期重新同步，不做空指针检查，调用方须保证 decoder 非空。
  */
void protocol_v2_decoder_reset(protocol_v2_decoder_t *decoder)
{
    memset(decoder, 0, sizeof(*decoder));
    decoder->state = PROTOCOL_V2_RX_WAIT_SOF0;
}

/* ------------------------------ 帧合法性校验 ------------------------------ */

/**
  * @fn      protocol_v2_is_known_type
  * @brief   判断帧类型码是否落在协议定义的连续取值区间内。
  * @param   type: 待判定的帧类型码
  * @retval  true 表示类型已定义
  */
static bool protocol_v2_is_known_type(uint8_t type)
{
    return type >= PROTOCOL_V2_TYPE_STATUS && type <= PROTOCOL_V2_TYPE_HOST_POWER;
}

/**
  * @fn      protocol_v2_validate_command
  * @brief   校验 COMMAND 帧的载荷结构，并按命令号逐条核对参数长度。
  * @param   frame: 待校验的帧
  * @retval  PROTOCOL_V2_ERR_OK 表示合法；否则返回对应错误码
  * @note    文本类命令（USB/BLE 名称等）额外要求载荷为可打印 ASCII，
  *          以免把控制字符写进 flash 记录。
  */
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

/**
  * @fn      protocol_v2_payload_length_valid
  * @brief   按帧类型核对载荷长度是否符合该类型的固定或变长约定。
  * @param   frame: 待校验的帧
  * @retval  true 表示长度合法
  * @note    HID_INPUT 的长度由载荷内自带的 length 字段决定；
  *          未单列的类型直接放行，交给上层业务判断。
  */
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

/* ------------------------------ 增量解码 ------------------------------ */

/**
  * @fn      protocol_v2_decoder_feed
  * @brief   向状态机送入一个字节，逐级推进 SOF0/SOF1/帧头/载荷/CRC 各阶段。
  * @param   decoder: 解码器上下文
  * @param   byte: 新到达的字节
  * @param   out_frame: 解出完整帧时的输出位置
  * @retval  NEED_MORE 表示还需继续喂字节；FRAME_READY 表示解出合法帧；
  *          其余为具体错误码
  * @note    帧头阶段发现版本、类型或长度异常会立即复位并返回错误；
  *          CRC 阶段校验通过后才把载荷拷贝到 out_frame。
  */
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

/* ------------------------------ 帧编码 ------------------------------ */

/**
  * @fn      protocol_v2_encode
  * @brief   把帧结构体序列化成线上字节流，追加 SOF、版本与 CRC32。
  * @param   frame: 待编码的帧
  * @param   out_buffer: 输出缓冲区
  * @param   out_capacity: 输出缓冲区可用字节数
  * @retval  实际写出的总字节数；参数或容量不满足时返回 0
  * @note    出口处再次核对类型与载荷长度，保证不会放出非法帧。
  */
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

/* ------------------------------ 帧构造 ------------------------------ */

/**
  * @fn      frame_init
  * @brief   把帧结构体清零并写入类型、序号与载荷长度，作为各 build 函数的公共起点。
  * @param   frame: 待初始化的帧
  * @param   type: 帧类型码
  * @param   seq: 帧序号
  * @param   len: 载荷长度
  * @retval  true 表示初始化成功；false 表示参数非法
  */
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

/**
  * @fn      protocol_v2_build_status
  * @brief   构造固定 8 字节载荷的 STATUS 帧，上报模式、信道、链路与电量等状态。
  * @param   seq: 帧序号
  * @param   status: 状态结构体
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功
  */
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

/**
  * @fn      protocol_v2_build_hid
  * @brief   构造 HID_INPUT 帧，载荷为 report_id + flags + 长度 + 报告内容。
  * @param   seq: 帧序号
  * @param   hid: HID 报告结构体
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功；false 表示报告过长或参数非法
  */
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

/**
  * @fn      protocol_v2_build_command_raw
  * @brief   用裸参数指针构造 COMMAND 帧，载荷为命令号 + 参数长度 + 参数。
  * @param   seq: 帧序号
  * @param   command_id: 命令号
  * @param   params: 参数起始地址，param_len 为 0 时可为 NULL
  * @param   param_len: 参数字节数
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功；false 表示参数非法或载荷超长
  * @note    参数长度不受 PROTOCOL_V2_PARAM_MAX 限制，供超过 16 字节的板级表使用。
  */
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

/**
  * @fn      protocol_v2_build_command
  * @brief   用定长参数结构体构造 COMMAND 帧，实际编码交给 protocol_v2_build_command_raw()。
  * @param   seq: 帧序号
  * @param   command: 命令结构体
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功；false 表示参数超出结构体槽位或参数非法
  * @note    结构体里只有 PROTOCOL_V2_PARAM_MAX 个槽位，param_len 再大就会读过
  *          command->params 的末尾；更长的参数块必须走 protocol_v2_build_command_raw()。
  *          （这里原来硬编码成 8u，把每一条 9~12 字节的蓝牙名都静默拒掉了。）
  */
bool protocol_v2_build_command(uint8_t seq, const protocol_v2_command_t *command,
                               protocol_v2_frame_t *out_frame)
{
    if (command == NULL || command->param_len > PROTOCOL_V2_PARAM_MAX) {
        return false;
    }
    return protocol_v2_build_command_raw(seq, command->command_id,
                                         command->params, command->param_len,
                                         out_frame);
}

/**
  * @fn      protocol_v2_build_ack
  * @brief   构造固定 3 字节载荷的 ACK 帧，回带被应答帧的类型、序号与处理结果。
  * @param   seq: 本帧的序号
  * @param   ack: 应答信息结构体
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功
  */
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

/**
  * @fn      protocol_v2_build_event
  * @brief   构造 EVENT 帧，载荷为事件号 + 参数长度 + 参数。
  * @param   seq: 帧序号
  * @param   event: 事件结构体
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功；false 表示参数过长或参数非法
  * @note    事件参数上限为 8 字节，超出说明上层拼装出错。
  */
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

/**
  * @fn      protocol_v2_build_gpio_state
  * @brief   构造 GPIO_STATE 帧，把 32 位电平值与 32 位有效位掩码按小端拆成 8 字节载荷。
  * @param   seq: 帧序号
  * @param   levels: 各引脚电平，位 0 对应引脚 0
  * @param   valid_mask: 参与上报的引脚掩码
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功
  */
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

/**
  * @fn      protocol_v2_build_raw
  * @brief   构造固定 PROTOCOL_V2_RAW_SIZE 字节载荷的 RAW 帧，用于透传无线原始报文。
  * @param   seq: 帧序号
  * @param   data: 原始报文字节
  * @param   len: 报文长度，必须等于 PROTOCOL_V2_RAW_SIZE
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功
  */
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

/**
  * @fn      protocol_v2_build_hid_output
  * @brief   构造 HID_OUTPUT 帧，把主机下发的 LED 掩码单独成帧。
  * @param   seq: 帧序号
  * @param   led_mask: LED 状态掩码
  * @param   out_frame: 构造出的帧
  * @retval  true 表示构造成功
  */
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
