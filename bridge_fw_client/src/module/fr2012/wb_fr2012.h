/* FR2012 模组的线上码表（仅本模组驱动使用）。
 *
 * 换模组时新增同级目录，不要在本文件里加别的模组的常量。
 */
#pragma once

/* ---- 线上帧类型 ---- */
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

/* ---- 线上模式编码（SET_MODE 参数 / STATUS 首字节） ---- */
#define WB_WIRE_MODE_BLE 0u
#define WB_WIRE_MODE_2G4 1u
#define WB_WIRE_MODE_USB 2u

/* ---- 命令码 ---- */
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
/* 命令码合法区间：0x31..0x3E、0x40..0x51（0x3F 保留）。 */
#define WB_CMD_MAX WB_CMD_DEEP_SLEEP
#define WB_CMD_GAP 0x3Fu

/* ---- HID 报告的 report_id 分配 ---- */
#define WB_RID_KEYBOARD 1u
#define WB_RID_NKRO     2u
#define WB_RID_MOUSE    3u
#define WB_RID_CONSUMER 4u
#define WB_RID_SYSTEM   5u

/* ---- 协议固定长度与字段值 ---- */
#define WB_STATUS_LEN 8u
#define WB_LINK_CONNECTED 3u
#define WB_TUNNEL_MAX_LEN 32u
#define WB_USB_NAME_MAX 21u
#define WB_USB_MANUFACTURER_MAX 21u
#define WB_BLE_TEXT_MAX 24u
#define WB_BLE_NAME_MAX 12u

/* ---- 协议主动事件 ---- */
#define WB_EVT_LINK 0x01u
#define WB_EVT_BATTERY_LOW 0x02u
#define WB_EVT_CHARGING 0x03u
#define WB_EVT_PROTOCOL_ERROR 0x04u
#define WB_EVT_USB_CONFIG_RESULT 0x05u
#define WB_EVT_WAKEUP 0x06u
