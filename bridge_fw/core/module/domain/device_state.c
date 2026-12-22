#include "device_state.h"

#include <string.h>

#include "protocol_v2.h"

void device_state_init(device_state_t *state)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->mode = DEVICE_MODE_BLE;
    state->channel = 0;
    state->link_state = LINK_STATE_IDLE;
    state->link_intent = LINK_INTENT_RECONNECT;
    state->led_mask = 0;
    state->battery_raw = 0u;
    state->battery_percent = 0xFFu; /* 在主控写回之前保持未知 */
    state->battery_state = 0u;
    state->battery_input = 0u;
}

device_mode_t device_state_get_mode(const device_state_t *state)
{
    return (state != NULL) ? state->mode : DEVICE_MODE_BLE;
}

link_state_t device_state_get_link_state(const device_state_t *state)
{
    return (state != NULL) ? state->link_state : LINK_STATE_IDLE;
}

uint8_t device_state_get_channel(const device_state_t *state)
{
    return (state != NULL) ? state->channel : 0u;
}

void device_state_set_link_state(device_state_t *state, link_state_t new_state)
{
    if (state != NULL) {
        state->link_state = new_state;
    }
}

void device_state_set_led_mask(device_state_t *state, uint8_t led_mask)
{
    if (state != NULL) {
        state->led_mask = led_mask;
    }
}

void device_state_set_led_bits(device_state_t *state, uint8_t mask, bool is_set)
{
    if (state == NULL) {
        return;
    }
    if (is_set) {
        state->led_mask |= mask;
    } else {
        state->led_mask = (uint8_t)(state->led_mask & (uint8_t)~mask);
    }
}

void device_state_set_battery_status(device_state_t *state, uint8_t percent,
                                     uint8_t battery_state)
{
    if (state == NULL) {
        return;
    }
    state->battery_percent = (percent <= 100u) ? percent : 0xFFu;
    state->battery_state = battery_state;
    device_state_set_led_bits(state, PROTOCOL_V2_LED_BATTERY_CHARGING,
                              (battery_state & PROTOCOL_V2_BATTERY_STATE_CHARGING) != 0u);
    device_state_set_led_bits(state, PROTOCOL_V2_LED_BATTERY_FULL,
                              (battery_state & PROTOCOL_V2_BATTERY_STATE_FULL) != 0u);
}
