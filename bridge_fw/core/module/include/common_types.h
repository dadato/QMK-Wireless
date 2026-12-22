#ifndef COMMON_TYPES_H
#define COMMON_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DEVICE_MODE_BLE = 0,
    DEVICE_MODE_DONGLE = 1,
    DEVICE_MODE_USB = 2,
} device_mode_t;

typedef enum {
    LINK_STATE_IDLE = 0,
    LINK_STATE_ADVERTISING = 1,
    LINK_STATE_CONNECTING = 2,
    LINK_STATE_CONNECTED = 3,
    LINK_STATE_OFFLINE = 4,
} link_state_t;

typedef enum {
    LINK_INTENT_NONE = 0,
    LINK_INTENT_RECONNECT = 1,
    LINK_INTENT_PAIRING = 2,
    LINK_INTENT_CLEAR_BONDING = 3,
} link_intent_t;

typedef enum {
    APP_EVENT_LINK_STATE_CHANGED = 0x10,
    APP_EVENT_HID_REPORT_RECEIVED = 0x11,
    APP_EVENT_COMMAND_RECEIVED = 0x12,
    APP_EVENT_BATTERY_UPDATED = 0x13,
    APP_EVENT_HID_OUTPUT_RECEIVED = 0x14,
    APP_EVENT_USB_PLUG_IN = 0x15,
    APP_EVENT_USB_PLUG_OUT = 0x16,
    APP_EVENT_PROTOCOL_ERROR = 0x17,
    APP_EVENT_RAW_REPORT_RECEIVED = 0x18,
    APP_EVENT_BATTERY_STATUS_CHANGED = 0x19,
} app_event_id_t;

typedef enum {
    APP_EVENT_PRIORITY_LOW = 0,
    APP_EVENT_PRIORITY_NORMAL = 1,
    APP_EVENT_PRIORITY_HIGH = 2,
} app_event_priority_t;

typedef struct {
    app_event_id_t id;
    app_event_priority_t priority;
    const void *payload;
    uint8_t payload_len;
} app_event_t;

typedef void (*app_event_cb_t)(void *owner_ctx, const app_event_t *event, void *user_data);

#ifdef __cplusplus
}
#endif

#endif
