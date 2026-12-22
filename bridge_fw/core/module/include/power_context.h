#ifndef POWER_CONTEXT_H
#define POWER_CONTEXT_H

#include "common_types.h"
#include "device_state.h"
#include "hal_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const hal_context_t *hal;
    device_state_t *device;
    app_event_cb_t event_cb;
    void *event_owner_ctx;
    uint16_t sample_period_ms;
    uint16_t divider_ratio;
    uint16_t raw;
    uint16_t pin_mv;
    uint16_t battery_mv;
    uint32_t last_sample_ms;
    uint32_t last_charge_sample_ms;
    uint8_t source;
    bool sample_valid;
    uint8_t host_battery_state;
    uint8_t charge_input_bits;
    bool charge_sample_valid;
    bool charge_monitor_ready;
} power_context_t;

void power_context_init(power_context_t *ctx,
                        const hal_context_t *hal,
                        device_state_t *device,
                        app_event_cb_t event_cb,
                        void *event_owner_ctx);
void power_manager_tick(power_context_t *ctx, uint32_t now_ms);

void power_manager_restore(power_context_t *ctx);
bool power_manager_config_sample(power_context_t *ctx, uint16_t period_ms,
                                  uint16_t divider_ratio);
bool power_manager_set_source(power_context_t *ctx, uint8_t source);
void power_manager_voltage_payload(const power_context_t *ctx, uint8_t payload[12]);

/* 外部输入模式下应用主控电量，自采样模式拒绝覆盖。 */
bool power_manager_apply_host_status(power_context_t *ctx,
                                     uint8_t percent,
                                     uint8_t battery_state);

#ifdef __cplusplus
}
#endif

#endif
