/**
  ******************************************************************************
  * @file    power_manager.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   电源管理实现：管理电量采样来源（主控上报/模组 ADC 自采样）、
  *          电池电压采样与百分比换算、充电/充满引脚监测及其持久化配置。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组领域层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "power_context.h"

#include <string.h>

#include "protocol_v2.h"
#include "bond_store.h"
#include "pin_config.h"

#define POWER_CHARGE_SAMPLE_MS 50u

/**
  * @fn      sample_charge_pins
  * @brief   读取充电检测与充满检测引脚电平，按有效电平折算为电池状态位。
  * @param   ctx: 电源上下文
  * @retval  PROTOCOL_V2_BATTERY_STATE_xxx 状态位掩码；监视未就绪或参数非法时返回 0
  */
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

/**
  * @fn      charge_monitor_init
  * @brief   把充电检测与充满检测引脚配置为输入（分别下拉/上拉），成功后置就绪标志。
  * @param   ctx: 电源上下文
  * @retval  None
  * @note    任一步失败即返回，charge_monitor_ready 保持 false，后续采样直接跳过。
  */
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

/**
  * @fn      power_context_init
  * @brief   初始电源上下文：绑定 HAL/设备状态/事件回调，设置采样默认参数，
  *          初始化充电监视并完成首次充电状态采样与同步。
  * @param   ctx: 待初始化的电源上下文
  * @param   hal: 硬件抽象层上下文
  * @param   device: 设备状态对象指针
  * @param   event_cb: 应用层事件回调
  * @param   event_owner_ctx: 回调透传上下文
  * @retval  None
  */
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

/**
  * @fn      apply_source
  * @brief   切换电量来源（0=主控上报，1=模组 ADC 自采样），并重置采样缓存及相关状态。
  * @param   ctx: 电源上下文
  * @param   source: 目标来源（0 或 1）
  * @retval  true: 切换成功；false: 自采样模式下 ADC 初始化失败
  * @note    切到自采样时启动 ADC，切回外部输入时停止 ADC。
  */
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

/**
  * @fn      power_manager_restore
  * @brief   从 Flash 恢复电量采样配置（周期、分压比、来源）；若来源为自采样但
  *          PD0 已被 GPIO 占用或 ADC 启动失败，则安全回落到外部输入来源。
  * @param   ctx: 电源上下文
  * @retval  None
  */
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

/**
  * @fn      power_manager_config_sample
  * @brief   校验并持久化电量采样周期与分压比；参数变化时作废当前采样并重置采样计时。
  * @param   ctx: 电源上下文
  * @param   period_ms: 采样周期（20..60000 ms）
  * @param   divider_ratio: 分压比（10..640）
  * @retval  true: 已受理（含参数未变化）；false: 参数越界或写入 Flash 失败
  */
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

/**
  * @fn      power_manager_set_source
  * @brief   校验并持久化电量来源，再实际切换到该来源；切换失败时回滚持久化的来源值。
  * @param   ctx: 电源上下文
  * @param   source: 目标来源（0=主控上报，1=ADC 自采样）
  * @retval  true: 切换成功；false: 参数非法、持久化失败或切换失败
  */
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

/**
  * @fn      power_manager_voltage_payload
  * @brief   按协议格式填充电压状态应答载荷：来源、有效标志、原始值、引脚电压、
  *          电池电压、采样周期与分压比（小端序）。
  * @param   ctx: 电源上下文
  * @param   payload: 输出缓冲区，长度 12 字节
  * @retval  None
  */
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

/**
  * @fn      charge_monitor_tick
  * @brief   以 POWER_CHARGE_SAMPLE_MS 为周期采样充电/充满引脚，状态变化时更新设备状态。
  * @param   ctx: 电源上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  true: 本次检测到充电状态变化（调用方应发出状态变化事件）；false: 无变化或未就绪
  */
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

/**
  * @fn      power_manager_tick
  * @brief   电源管理周期任务：处理充电状态变化事件；在自采样模式下按周期读取 ADC，
  *          换算引脚电压、电池电压与电量百分比并更新设备状态与上报更新事件。
  * @param   ctx: 电源上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  None
  * @note    主循环持续排空 FIFO，周期上报使用最近采样，不读取滞留旧值。
  */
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

/**
  * @fn      power_manager_apply_host_status
  * @brief   接收主控写回的电量百分比与电池状态（仅外部来源模式下有效），
  *          校验后更新设备状态与 LED 指示。
  * @param   ctx: 电源上下文
  * @param   percent: 电量百分比（0..100）
  * @param   battery_state: 电池状态位（充电/充满/低电）
  * @retval  true: 已受理；false: 来源不是外部输入、参数越界或含未知状态位
  */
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
