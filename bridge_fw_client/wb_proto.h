/* 仅支持桌面基础固件UART v3，不兼容旧桥协议。
 * D3 91 | VERSION TYPE SEQ LEN | PAYLOAD | CRC32_LE
 * CRC覆盖VERSION..PAYLOAD：反射EDB88320，初值/最终异或FFFFFFFF。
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
#define WB_MAX_PAYLOAD 64u
#define WB_FRAME_MAX (WB_FRAME_OVERHEAD + WB_MAX_PAYLOAD)

#define WB_TYPE_STATUS  0x20u
#define WB_TYPE_HID     0x21u
#define WB_TYPE_COMMAND 0x22u
#define WB_TYPE_ACK     0x23u
#define WB_TYPE_EVENT   0x24u
#define WB_TYPE_LED     0x25u
#define WB_TYPE_GPIO    0x26u
#define WB_TYPE_RAW     0x27u
#define WB_TYPE_BATTERY_VOLTAGE 0x28u
#define WB_TYPE_RF_TEST_STATUS 0x29u
#define WB_TYPE_BUILD_TIME     0x2Au
#define WB_TYPE_MAX     WB_TYPE_BUILD_TIME

#define WB_CMD_SET_MODE    0x31u
#define WB_CMD_SET_CHANNEL 0x32u
#define WB_CMD_RECONNECT   0x33u
#define WB_CMD_PAIR        0x34u
#define WB_CMD_CLEAR       0x35u
#define WB_CMD_SLEEP       0x36u
#define WB_CMD_RESET       0x37u
#define WB_CMD_GET_STATUS  0x38u
#define WB_CMD_OFFLINE     0x39u
#define WB_CMD_BATTERY     0x3Au
#define WB_CMD_BLE_NAME    0x3Bu
#define WB_CMD_PIN_CONFIG  0x3Cu
#define WB_CMD_COMMIT      0x3Du
#define WB_CMD_RESET_PIN   0x3Eu
#define WB_CMD_GET_PIN     0x40u
#define WB_CMD_CONFIG_BATTERY_SAMPLE 0x41u
#define WB_CMD_SET_BATTERY_SOURCE 0x42u
#define WB_CMD_GET_BATTERY_VOLTAGE 0x43u
#define WB_CMD_SET_USB_NAME 0x44u
#define WB_CMD_SET_USB_IDS  0x45u
#define WB_EVT_USB_CONFIG_RESULT 0x05u /* EVENT参数：command, 原seq, status；0表示接收器已保存并应用 */
#define WB_USB_NAME_MAX 21u
#define WB_CMD_RF_TEST_START 0x46u
#define WB_CMD_RF_TEST_STOP 0x47u
#define WB_CMD_RF_TEST_GET_STATUS 0x48u
#define WB_CMD_SET_BLE_IDS 0x49u
#define WB_CMD_GET_BUILD_TIME 0x4Au
#define WB_CMD_SET_BLE_BATTERY_REPORT 0x4Bu
#define WB_CMD_FACTORY_RESET 0x4Cu
#define WB_CMD_SET_BLE_MANUFACTURER 0x4Du
#define WB_CMD_SET_BLE_PRODUCT_NAME 0x4Eu
#define WB_CMD_SET_USB_MANUFACTURER 0x4Fu
#define WB_CMD_SET_USB_AUTO_SYNC 0x50u
#define WB_CMD_DEEP_SLEEP 0x51u /* 模组深睡，UART RX 唤醒 */
#define WB_EVT_WAKEUP 0x06u     /* EVENT 参数：1 字节，0=UART RX 唤醒 */
#define WB_USB_MANUFACTURER_MAX 21u
#define WB_BLE_TEXT_MAX 24u
#define WB_RF_TEST_MODE_CW 1u
#define WB_RF_TEST_STATUS_LEN 9u

/* wb_tx_hid()使用报告ID，不是UART命令码。 */
#define WB_CMD_HID_KEYBOARD 1u
#define WB_CMD_HID_NKRO     2u
#define WB_CMD_HID_MOUSE    3u
#define WB_CMD_HID_CONSUMER 4u
#define WB_CMD_HID_SYSTEM   5u
#define WB_REPORT_KBD_LEN 8u
#define WB_REPORT_NKRO_LEN 31u
#define WB_REPORT_MOUSE_LEN 4u
#define WB_REPORT_CONSUMER_LEN 2u
#define WB_REPORT_SYSTEM_LEN 1u
#define WB_TUNNEL_MAX_LEN 32u
#define WB_STATUS_LEN 8u
#define WB_LINK_CONNECTED 3u

#define WB_WIRE_MODE_BLE 0u
#define WB_WIRE_MODE_2G4 1u
#define WB_WIRE_MODE_USB 2u

/* QMK/UI枚举与三个线上模式独立，发送时必须转换。 */
#define WB_MODE_USB 0u
#define WB_MODE_BLE 1u
#define WB_MODE_BLE_PAIR 2u
#define WB_MODE_2G4 3u
#define WB_MODE_2G4_PAIR 4u
#define WB_WL_USB 0u
#define WB_WL_IDLE 1u
#define WB_WL_BLE_PAIRING 2u
#define WB_WL_2G4_PAIRING 3u
#define WB_WL_BLE_LINKED 4u
#define WB_WL_2G4_LINKED 5u
#define WB_WL_BLE_DISCONN 6u
#define WB_WL_2G4_DISCONN 7u
#define WB_WL_SLEEP 9u /* 本地OFFLINE状态，不表示模块深睡 */
#define WB_WL_UNKNOWN 0xFFu

/* 协议错误码保持原值，不映射为旧UI错误。 */
#define WB_ECODE_UNKNOWN_TYPE 0x04u
#define WB_ECODE_TIMEOUT 0x05u
#define WB_ECODE_BUSY 0x06u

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
