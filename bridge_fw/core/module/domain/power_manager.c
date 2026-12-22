#include "power_context.h"

#include <string.h>

#include "protocol_v2.h"
#include "bond_store.h"
#include "pin_config.h"

#define POWER_CHARGE_SAMPLE_MS 50u

static uint8_t sample_charge_pins(const power_context_t *ctx)
{
    uint8_t bits = 0u;

    if (ctx == NULL || !ctx->charge_monitor_ready ||
        ctx->hal == NULL || ctx->hal->gpio == NULL ||
        ctx->hal->gpio->read == NULL) {
        return 0u;
    }
    if ((uint8_t)(ctx->hal->gpio->read(PIN_MAP_CHARGE_PIN_ID) ? 1u : 0u) ==
        PIN_MAP_CHARGE_ACTIVE_LEVEL) {
        bits |= PROTOCOL_V2_BATTERY_STATE_CHARGING;
    }
    if ((uint8_t)(ctx->hal->gpio->read(PIN_MAP_FULL_PIN_ID) ? 1u : 0u) ==
        PIN_MAP_FULL_ACTIVE_LEVEL) {
        bits |= PROTOCOL_V2_BATTERY_STATE_FULL;
    }
    return bits;
}

static void charge_monitor_init(power_context_t *ctx)
{
    pin_setup_t setup;

    if (ctx == NULL || ctx->hal == NULL || ctx->hal->gpio == NULL ||
        ctx->hal->gpio->apply == NULL || ctx->hal->gpio->read == NULL ||
        ctx->hal->system == NULL || ctx->hal->system->get_tick_ms == NULL) {
        return;
    }
    memset(&setup, 0, sizeof(setup));
    setup.owner = PIN_FLAG_OWNER_CPU;
    setup.is_output = 0u;
    setup.func = PIN_MAP_FUNC_GPIO;
    setup.pin_id = PIN_MAP_CHARGE_PIN_ID;
    setup.pull = PIN_FLAG_PULL_DOWN;
    if (!ctx->hal->gpio->apply(&setup)) {
        return;
    }
    setup.pin_id = PIN_MAP_FULL_PIN_ID;
    setup.pull = PIN_FLAG_PULL_UP;
    if (!ctx->hal->gpio->apply(&setup)) {
        return;
    }
    ctx->charge_monitor_ready = true;
}

void power_context_init(power_context_t *ctx,
                        const hal_context_t *hal,
                        device_state_t *device,
                        app_event_cb_t event_cb,
                        void *event_owner_ctx)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->hal = hal;
    ctx->device = device;
    ctx->event_cb = event_cb;
    ctx->event_owner_ctx = event_owner_ctx;
    ctx->sample_period_ms = 200u;
    ctx->divider_ratio = 55u;
    charge_monitor_init(ctx);
    ctx->charge_input_bits = sample_charge_pins(ctx);
    ctx->charge_sample_valid = true;
    ctx->last_charge_sample_ms = (hal != NULL && hal->system != NULL &&
                                  hal->system->get_tick_ms != NULL)
                                     ? hal->system->get_tick_ms() : 0u;
    if (device != NULL) {
        device_state_set_battery_status(device, device->battery_percent,
                                        ctx->charge_input_bits);
    }
}

static bool apply_source(power_context_t *ctx, uint8_t source)
{
    if (source == 1u) {
        if (ctx->hal->adc == NULL || ctx->hal->adc->init == NULL ||
            !ctx->hal->adc->init()) {
            return false;
        }
    } else if (ctx->hal->adc != NULL && ctx->hal->adc->stop != NULL) {
        ctx->hal->adc->stop();
    }
    ctx->source = source;
    ctx->host_battery_state = 0u;
    ctx->sample_valid = false;
    ctx->raw = 0u;
    ctx->pin_mv = 0u;
    ctx->battery_mv = 0u;
    ctx->last_sample_ms = ctx->hal->system->get_tick_ms();
    device_state_set_battery_status(ctx->device, 0xFFu, ctx->charge_input_bits);
    return true;
}

void power_manager_restore(power_context_t *ctx)
{
    uint16_t period_ms;
    uint16_t divider_ratio;
    uint8_t source;

    if (!bond_store_load_battery_config(&period_ms, &divider_ratio, &source)) {
        return;
    }
    ctx->sample_period_ms = period_ms;
    ctx->divider_ratio = divider_ratio;
    if (source == 1u) {
        uint32_t levels = 0u;
        uint32_t valid = 0u;

        pin_config_snapshot(&levels, &valid);
        if ((valid & (1uL << PIN_MAP_ID(3u, 0u))) == 0u &&
            apply_source(ctx, 1u)) {
            return;
        }
        /* 持久化来源为自采样但PD0已被GPIO占用或ADC启动失败，安全回落外部输入。 */
    }
    ctx->source = 0u;
    ctx->last_sample_ms = ctx->hal->system->get_tick_ms();
}

bool power_manager_config_sample(power_context_t *ctx, uint16_t period_ms,
                                  uint16_t divider_ratio)
{
    if (period_ms < 20u || period_ms > 60000u ||
        divider_ratio < 10u || divider_ratio > 640u) {
        return false;
    }
    if (period_ms == ctx->sample_period_ms && divider_ratio == ctx->divider_ratio) {
        return true;
    }
    if (!bond_store_save_battery_config(period_ms, divider_ratio, ctx->source)) {
        return false;
    }
    ctx->sample_period_ms = period_ms;
    ctx->divider_ratio = divider_ratio;
    ctx->sample_valid = false;
    ctx->last_sample_ms = ctx->hal->system->get_tick_ms();
    return true;
}

bool power_manager_set_source(power_context_t *ctx, uint8_t source)
{
    if (source > 1u) {
        return false;
    }
    if (source == ctx->source) {
        return true;
    }
    if (!bond_store_save_battery_config(ctx->sample_period_ms,
                                        ctx->divider_ratio, source)) {
        return false;
    }
    if (!apply_source(ctx, source)) {
        (void)bond_store_save_battery_config(ctx->sample_period_ms,
                                              ctx->divider_ratio, ctx->source);
        return false;
    }
    return true;
}

void power_manager_voltage_payload(const power_context_t *ctx, uint8_t payload[12])
{
    uint16_t values[5];
    uint8_t i;

    payload[0] = ctx->source;
    payload[1] = ctx->sample_valid ? 1u : 0u;
    values[0] = ctx->sample_valid ? ctx->raw : 0u;
    values[1] = ctx->sample_valid ? ctx->pin_mv : 0u;
    values[2] = ctx->sample_valid ? ctx->battery_mv : 0u;
    values[3] = ctx->sample_period_ms;
    values[4] = ctx->divider_ratio;
    for (i = 0u; i < 5u; ++i) {
        payload[2u + 2u * i] = (uint8_t)values[i];
        payload[3u + 2u * i] = (uint8_t)(values[i] >> 8);
    }
}

static bool charge_monitor_tick(power_context_t *ctx, uint32_t now_ms)
{
    uint8_t bits;

    if (!ctx->charge_monitor_ready) {
        return false;
    }
    if (ctx->charge_sample_valid &&
        (uint32_t)(now_ms - ctx->last_charge_sample_ms) < POWER_CHARGE_SAMPLE_MS) {
        return false;
    }
    ctx->last_charge_sample_ms = now_ms;
    ctx->charge_sample_valid = true;
    bits = sample_charge_pins(ctx);
    if (bits == ctx->charge_input_bits) {
        return false;
    }
    ctx->charge_input_bits = bits;
    device_state_set_battery_status(ctx->device, ctx->device->battery_percent,
                                    (uint8_t)(ctx->host_battery_state |
                                              ctx->charge_input_bits));
    return true;
}

void power_manager_tick(power_context_t *ctx, uint32_t now_ms)
{
    uint16_t raw;
    uint32_t mv;
    uint8_t percent;
    app_event_t event;

    if (charge_monitor_tick(ctx, now_ms)) {
        memset(&event, 0, sizeof(event));
        event.id = APP_EVENT_BATTERY_STATUS_CHANGED;
        event.priority = APP_EVENT_PRIORITY_NORMAL;
        if (ctx->event_cb != NULL) {
            ctx->event_cb(ctx->event_owner_ctx, &event, NULL);
        }
    }
    if (ctx->source != 1u) {
        return;
    }
    /* 主循环持续排空FIFO，周期上报使用最近采样，不读取滞留旧值。 */
    if (!ctx->hal->adc->read_raw(&raw)) {
        return;
    }
    if ((uint32_t)(now_ms - ctx->last_sample_ms) < ctx->sample_period_ms) {
        return;
    }
    ctx->last_sample_ms = now_ms;
    ctx->raw = raw;
    ctx->pin_mv = (uint16_t)(((uint32_t)raw * 1200u + 512u) / 1024u);
    mv = ((uint32_t)raw * 1200u * ctx->divider_ratio + 5120u) / 10240u;
    ctx->battery_mv = (uint16_t)(mv > 65535u ? 65535u : mv);
    ctx->sample_valid = true;
    /* 沿用原工程3000～4180mV百分比区间，不增加低压阈值配置。 */
    percent = mv <= 3000u ? 0u : mv >= 4180u ? 100u :
              (uint8_t)((mv - 3000u) * 100u / 1180u);
    device_state_set_battery_status(ctx->device, percent,
                                    (uint8_t)(ctx->host_battery_state |
                                              ctx->charge_input_bits));
    memset(&event, 0, sizeof(event));
    event.id = APP_EVENT_BATTERY_UPDATED;
    event.priority = APP_EVENT_PRIORITY_NORMAL;
    if (ctx->event_cb != NULL) {
        ctx->event_cb(ctx->event_owner_ctx, &event, NULL);
    }
}

bool power_manager_apply_host_status(power_context_t *ctx,
                                     uint8_t percent,
                                     uint8_t battery_state)
{
    if (ctx == NULL || ctx->device == NULL || ctx->source != 0u || percent > 100u ||
        (battery_state & (uint8_t)~(PROTOCOL_V2_BATTERY_STATE_CHARGING |
                                    PROTOCOL_V2_BATTERY_STATE_FULL |
                                    PROTOCOL_V2_BATTERY_STATE_LOW)) != 0u) {
        return false;
    }
    ctx->host_battery_state = battery_state;
    device_state_set_battery_status(ctx->device, percent,
                                    (uint8_t)(ctx->host_battery_state |
                                              ctx->charge_input_bits));
    return true;
}
