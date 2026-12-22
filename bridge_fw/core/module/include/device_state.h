#ifndef DEVICE_STATE_H
#define DEVICE_STATE_H

#include "common_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    device_mode_t mode;
    uint8_t channel;
    link_state_t link_state;
    link_intent_t link_intent;
    uint8_t led_mask;
    bool is_offline;
    uint16_t battery_raw;
    uint8_t battery_percent;
    uint8_t battery_state;
    uint8_t battery_input;
    uint8_t active_report_id;
    uint8_t status_seq;
} device_state_t;

void device_state_init(device_state_t *state);
device_mode_t device_state_get_mode(const device_state_t *state);
link_state_t device_state_get_link_state(const device_state_t *state);
uint8_t device_state_get_channel(const device_state_t *state);
void device_state_set_link_state(device_state_t *state, link_state_t new_state);
void device_state_set_led_mask(device_state_t *state, uint8_t led_mask);
void device_state_set_led_bits(device_state_t *state, uint8_t mask, bool is_set);
void device_state_set_battery_status(device_state_t *state, uint8_t percent,
                                     uint8_t battery_state);

#ifdef __cplusplus
}
#endif

#endif
