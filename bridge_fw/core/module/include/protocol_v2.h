#ifndef PROTOCOL_V2_H
#define PROTOCOL_V2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROTOCOL_V2_SOF0              0xD3u
#define PROTOCOL_V2_SOF1              0x91u
#define PROTOCOL_V2_VERSION           0x03u
#define PROTOCOL_V2_HEADER_SIZE       6u
#define PROTOCOL_V2_CRC_SIZE          4u
#define PROTOCOL_V2_MAX_PAYLOAD       64u
#define PROTOCOL_V2_RAW_SIZE          32u
#define PROTOCOL_V2_MAX_FRAME_SIZE    (PROTOCOL_V2_HEADER_SIZE + PROTOCOL_V2_MAX_PAYLOAD + PROTOCOL_V2_CRC_SIZE)
#define PROTOCOL_V2_PIN_ENTRY_BYTES   5u
#define PROTOCOL_V2_PARAM_MAX         16u
#define PROTOCOL_V2_BLE_NAME_MAX      12u
#define PROTOCOL_V2_BLE_MANUFACTURER_MAX 24u
#define PROTOCOL_V2_BLE_PRODUCT_NAME_MAX 24u
#define PROTOCOL_V2_USB_NAME_MAX      21u
#define PROTOCOL_V2_USB_MANUFACTURER_MAX 21u

typedef enum {
    PROTOCOL_V2_TYPE_STATUS     = 0x20u,
    PROTOCOL_V2_TYPE_HID_INPUT  = 0x21u,
    PROTOCOL_V2_TYPE_COMMAND    = 0x22u,
    PROTOCOL_V2_TYPE_ACK        = 0x23u,
    PROTOCOL_V2_TYPE_EVENT      = 0x24u,
    PROTOCOL_V2_TYPE_HID_OUTPUT = 0x25u,
    PROTOCOL_V2_TYPE_GPIO_STATE = 0x26u,
    PROTOCOL_V2_TYPE_RAW        = 0x27u,
    PROTOCOL_V2_TYPE_BATTERY_VOLTAGE = 0x28u,
    PROTOCOL_V2_TYPE_RF_TEST_STATUS  = 0x29u,
    PROTOCOL_V2_TYPE_BUILD_TIME      = 0x2Au,
    PROTOCOL_V2_TYPE_HOST_POWER      = 0x2Bu,
} protocol_v2_type_t;

typedef enum {
    PROTOCOL_V2_ERR_OK                  = 0x00u,
    PROTOCOL_V2_ERR_BAD_CRC             = 0x01u,
    PROTOCOL_V2_ERR_BAD_LENGTH          = 0x02u,
    PROTOCOL_V2_ERR_UNSUPPORTED_VERSION = 0x03u,
    PROTOCOL_V2_ERR_UNKNOWN_TYPE        = 0x04u,
    PROTOCOL_V2_ERR_ACK_TIMEOUT         = 0x05u,
    PROTOCOL_V2_ERR_BUSY                = 0x06u,
    PROTOCOL_V2_ERR_LINK_UNAVAILABLE    = 0x07u,
} protocol_v2_error_t;

typedef enum {
    PROTOCOL_V2_CMD_ENTER_BOOT         = 0x08u,
    PROTOCOL_V2_CMD_SET_MODE           = 0x31u,
    PROTOCOL_V2_CMD_SET_CHANNEL        = 0x32u,
    PROTOCOL_V2_CMD_RECONNECT          = 0x33u,
    PROTOCOL_V2_CMD_PAIR               = 0x34u,
    PROTOCOL_V2_CMD_CLEAR_BONDING      = 0x35u,
    PROTOCOL_V2_CMD_SLEEP              = 0x36u,
    PROTOCOL_V2_CMD_RESET              = 0x37u,
    PROTOCOL_V2_CMD_GET_STATUS         = 0x38u,
    PROTOCOL_V2_CMD_SET_OFFLINE        = 0x39u,
    PROTOCOL_V2_CMD_SET_BATTERY_STATUS = 0x3Au,
    PROTOCOL_V2_CMD_SET_BLE_NAME       = 0x3Bu,
    PROTOCOL_V2_CMD_SET_PIN_CONFIG     = 0x3Cu,
    PROTOCOL_V2_CMD_COMMIT_PIN_CONFIG  = 0x3Du,
    PROTOCOL_V2_CMD_RESET_PIN_CONFIG   = 0x3Eu,
    PROTOCOL_V2_CMD_GET_PIN_STATE      = 0x40u,
    PROTOCOL_V2_CMD_CONFIG_BATTERY_SAMPLE = 0x41u,
    PROTOCOL_V2_CMD_SET_BATTERY_SOURCE = 0x42u,
    PROTOCOL_V2_CMD_GET_BATTERY_VOLTAGE = 0x43u,
    PROTOCOL_V2_CMD_SET_USB_NAME = 0x44u,
    PROTOCOL_V2_CMD_SET_USB_IDS = 0x45u,
    PROTOCOL_V2_CMD_RF_TEST_START = 0x46u,
    PROTOCOL_V2_CMD_RF_TEST_STOP = 0x47u,
    PROTOCOL_V2_CMD_RF_TEST_GET_STATUS = 0x48u,
    PROTOCOL_V2_CMD_SET_BLE_IDS       = 0x49u,
    PROTOCOL_V2_CMD_GET_BUILD_TIME    = 0x4Au,
    PROTOCOL_V2_CMD_SET_BLE_BATTERY_REPORT = 0x4Bu,
    PROTOCOL_V2_CMD_FACTORY_RESET     = 0x4Cu,
    PROTOCOL_V2_CMD_SET_BLE_MANUFACTURER = 0x4Du,
    PROTOCOL_V2_CMD_SET_BLE_PRODUCT_NAME = 0x4Eu,
    PROTOCOL_V2_CMD_SET_USB_MANUFACTURER = 0x4Fu,
    PROTOCOL_V2_CMD_SET_USB_AUTO_SYNC = 0x50u,
    PROTOCOL_V2_CMD_DEEP_SLEEP         = 0x51u,
} protocol_v2_command_id_t;

#define PROTOCOL_V2_BATTERY_STATE_CHARGING 0x01u
#define PROTOCOL_V2_BATTERY_STATE_FULL     0x02u
#define PROTOCOL_V2_BATTERY_STATE_LOW      0x04u
#define PROTOCOL_V2_LED_BATTERY_CHARGING   0x80u
#define PROTOCOL_V2_LED_BATTERY_FULL       0x40u
#define PROTOCOL_V2_BATTERY_INPUT_CHARGE   0x01u
#define PROTOCOL_V2_BATTERY_INPUT_FULL     0x02u

typedef enum {
    PROTOCOL_V2_EVT_LINK_STATE_CHANGED = 0x01u,
    PROTOCOL_V2_EVT_BATTERY_LOW        = 0x02u,
    PROTOCOL_V2_EVT_CHARGE_CHANGED     = 0x03u,
    PROTOCOL_V2_EVT_PROTOCOL_ERROR     = 0x04u,
    PROTOCOL_V2_EVT_USB_CONFIG_RESULT  = 0x05u,
    PROTOCOL_V2_EVT_WAKEUP             = 0x06u,
    PROTOCOL_V2_EVT_HOST_POWER_CHANGED = 0x07u,
} protocol_v2_event_id_t;

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t payload_len;
    uint8_t payload[PROTOCOL_V2_MAX_PAYLOAD];
} protocol_v2_frame_t;

typedef struct {
    uint8_t mode;
    uint8_t channel;
    uint8_t link_state;
    uint8_t led_mask;
    uint8_t battery_percent;
    uint8_t battery_state;
    uint8_t link_intent;
    uint8_t profile_tag;
} protocol_v2_status_t;

typedef struct {
    uint8_t report_id;
    uint8_t flags;
    uint8_t length;
    uint8_t data[PROTOCOL_V2_MAX_PAYLOAD - 3u];
} protocol_v2_hid_t;

typedef struct {
    uint8_t command_id;
    uint8_t param_len;
    uint8_t params[PROTOCOL_V2_PARAM_MAX];
} protocol_v2_command_t;

/* 成功 ACK 表示业务已受理（可进入有界队列），不保证无线送达或持久化完成。 */
typedef struct {
    uint8_t ack_type;
    uint8_t ack_seq;
    uint8_t status;
} protocol_v2_ack_t;

typedef struct {
    uint8_t event_id;
    uint8_t param_len;
    uint8_t params[8u];
} protocol_v2_event_t;

typedef enum {
    PROTOCOL_V2_DECODE_NEED_MORE = 0,
    PROTOCOL_V2_DECODE_FRAME_READY,
    PROTOCOL_V2_DECODE_BAD_CRC,
    PROTOCOL_V2_DECODE_BAD_LENGTH,
    PROTOCOL_V2_DECODE_BAD_VERSION,
    PROTOCOL_V2_DECODE_UNKNOWN_TYPE,
} protocol_v2_decode_result_t;

typedef enum {
    PROTOCOL_V2_RX_WAIT_SOF0 = 0,
    PROTOCOL_V2_RX_WAIT_SOF1,
    PROTOCOL_V2_RX_HEADER,
    PROTOCOL_V2_RX_PAYLOAD,
    PROTOCOL_V2_RX_CRC,
} protocol_v2_rx_state_t;

typedef struct {
    protocol_v2_rx_state_t state;
    uint8_t header_received;
    uint8_t payload_received;
    uint8_t crc_received;
    uint8_t payload_len;
    uint16_t frame_len;
    uint32_t crc_calculated;
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];
} protocol_v2_decoder_t;

uint32_t protocol_v2_crc32(const uint8_t *data, size_t length);
uint8_t protocol_v2_profile_tag(const uint8_t *entries, uint8_t count);
protocol_v2_error_t protocol_v2_validate_command(const protocol_v2_frame_t *frame);
void protocol_v2_decoder_init(protocol_v2_decoder_t *decoder);
void protocol_v2_decoder_reset(protocol_v2_decoder_t *decoder);
protocol_v2_decode_result_t protocol_v2_decoder_feed(protocol_v2_decoder_t *decoder,
                                                     uint8_t byte,
                                                     protocol_v2_frame_t *out_frame);
uint16_t protocol_v2_encode(const protocol_v2_frame_t *frame,
                            uint8_t *out_buffer, uint16_t out_capacity);
bool protocol_v2_build_status(uint8_t seq, const protocol_v2_status_t *status,
                              protocol_v2_frame_t *out_frame);
bool protocol_v2_build_hid(uint8_t seq, const protocol_v2_hid_t *hid,
                           protocol_v2_frame_t *out_frame);
bool protocol_v2_build_command(uint8_t seq, const protocol_v2_command_t *command,
                               protocol_v2_frame_t *out_frame);
bool protocol_v2_build_command_raw(uint8_t seq, uint8_t command_id,
                                   const uint8_t *params, uint8_t param_len,
                                   protocol_v2_frame_t *out_frame);
bool protocol_v2_build_ack(uint8_t seq, const protocol_v2_ack_t *ack,
                           protocol_v2_frame_t *out_frame);
bool protocol_v2_build_event(uint8_t seq, const protocol_v2_event_t *event,
                             protocol_v2_frame_t *out_frame);
bool protocol_v2_build_hid_output(uint8_t seq, uint8_t led_mask,
                                  protocol_v2_frame_t *out_frame);
bool protocol_v2_build_gpio_state(uint8_t seq, uint32_t levels, uint32_t valid_mask,
                                  protocol_v2_frame_t *out_frame);
bool protocol_v2_build_raw(uint8_t seq, const uint8_t *data, uint8_t len,
                           protocol_v2_frame_t *out_frame);

#ifdef __cplusplus
}
#endif

#endif
