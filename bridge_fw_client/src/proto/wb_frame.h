/* 帧层：字节流 ↔ wb_frame_t（当前实现为 UART v3 线格式）。
 *
 * D3 91 | VERSION TYPE SEQ LEN | PAYLOAD | CRC32_LE
 * CRC覆盖VERSION..PAYLOAD：反射EDB88320，初值/最终异或FFFFFFFF。
 *
 * 本层只管成帧、校验与重同步，不解释类型码语义：TYPE 的含义由
 * module/fr2012/wb_fr2012.h 与模组驱动定义，换帧格式时整体替换本目录。
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define WB_SOF0 0xD3u
#define WB_SOF1 0x91u
#define WB_VERSION 0x03u
#define WB_SOF_LEN 2u
#define WB_HDR_LEN 4u
#define WB_CRC_LEN 4u
#define WB_FRAME_OVERHEAD 10u
/* 线格式允许最大 64 字节载荷；小板可编译期收窄（实际最大用量 34 字节：
 * HID NKRO 31+3、RAW 32、身份文本 ≤26），收窄会同步缩小收发帧缓冲与队列长短帧尾部。 */
#ifndef WB_MAX_PAYLOAD
#    define WB_MAX_PAYLOAD 64u
#endif
#define WB_FRAME_MAX (WB_FRAME_OVERHEAD + WB_MAX_PAYLOAD)

/* 线格式允许的类型码范围，仅用于成帧校验与重同步。 */
#define WB_TYPE_MIN 0x20u
#define WB_TYPE_MAX 0x2Au

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[WB_MAX_PAYLOAD];
} wb_frame_t;

uint32_t wb_crc32(const uint8_t *data, uint16_t len);
uint16_t wb_encode(uint8_t *out, uint16_t cap, uint8_t type, uint8_t seq,
                   const uint8_t payload[], uint8_t len);
void wb_rx_reset(void);
bool wb_rx_byte(uint8_t b, wb_frame_t *out);
extern uint32_t wb_now_ms(void);
uint8_t wb_seq_next(void);
uint8_t wb_seq_peek(void);
