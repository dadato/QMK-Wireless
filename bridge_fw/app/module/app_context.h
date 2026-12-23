#ifndef APP_CONTEXT_H
#define APP_CONTEXT_H

#include "common_types.h"
#include "device_state.h"
#include "hal_context.h"
#include "link_context.h"
#include "power_context.h"
#include "uart_context.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    hal_context_t hal;
    device_state_t device;
    link_context_t link;
    power_context_t power;
    uart_link_context_t uart_link;
    uint32_t last_status_publish_ms;
    bool is_initialized;
} system_context_t;

void app_init(system_context_t *ctx);
void app_run(system_context_t *ctx);
void app_publish_event(system_context_t *ctx, const app_event_t *event);
void app_process_event(system_context_t *ctx, const app_event_t *event);
/* 接收器经桥链路上报 PC 挂起/恢复状态：0=awake，1=suspend。 */
void app_on_host_power(uint8_t state);

#endif
