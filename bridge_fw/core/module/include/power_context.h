/**
  ******************************************************************************
  * @file    power_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   电源管理上下文与接口定义。
  *          负责电池电压采样、充电／充满检测、电量来源切换与低电事件上报。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef POWER_CONTEXT_H
#define POWER_CONTEXT_H

#include "common_types.h"
#include "device_state.h"
#include "hal_context.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
  * @brief  电源管理上下文：采样配置、最近一次采样结果与充电检测状态。
  */
typedef struct {
    const hal_context_t *hal;       /*!< 指向 HAL 函数表 */
    device_state_t *device;         /*!< 指向共享的设备状态，电量结果写入此处 */
    app_event_cb_t event_cb;        /*!< 低电／充电事件的上报回调 */
    void *event_owner_ctx;          /*!< 回调时原样传回的拥有者上下文 */
    uint16_t sample_period_ms;      /*!< 电池电压采样周期，单位 ms */
    uint16_t divider_ratio;         /*!< 分压比，用于把引脚电压还原为电池电压 */
    uint16_t raw;                   /*!< 最近一次 ADC 原始采样值 */
    uint16_t pin_mv;                /*!< 引脚侧换算电压，单位 mV */
    uint16_t battery_mv;            /*!< 还原后的电池电压，单位 mV */
    uint32_t last_sample_ms;        /*!< 上一次电压采样时刻，单位 ms */
    uint32_t last_charge_sample_ms; /*!< 上一次充电检测采样时刻，单位 ms */
    uint8_t source;                 /*!< 电量来源：外部输入／自主采样 */
    bool sample_valid;              /*!< 电压采样结果是否有效 */
    uint8_t host_battery_state;     /*!< 主控上报的电量状态位 */
    uint8_t charge_input_bits;      /*!< 外部输入的充电／充满位 */
    bool charge_sample_valid;       /*!< 充电检测结果是否有效 */
    bool charge_monitor_ready;      /*!< 充电检测引脚已就绪 */
} power_context_t;

/**
  * @brief  初始化电源管理上下文并绑定 HAL、设备状态与事件回调
  * @param  ctx: 待初始化的电源上下文
  * @param  hal: HAL 函数表
  * @param  device: 共享的设备状态
  * @param  event_cb: 事件上报回调
  * @param  event_owner_ctx: 回调时原样传回的拥有者上下文
  * @retval None
  */
void power_context_init(power_context_t *ctx,
                        const hal_context_t *hal,
                        device_state_t *device,
                        app_event_cb_t event_cb,
                        void *event_owner_ctx);
/* 周期节拍：按配置周期采样电压与充电状态，并上报变化。 */
void power_manager_tick(power_context_t *ctx, uint32_t now_ms);

/* 从 Flash 记录恢复采样配置并生效。 */
void power_manager_restore(power_context_t *ctx);
/* 设置采样周期与分压比，参数非法时返回 false。 */
bool power_manager_config_sample(power_context_t *ctx, uint16_t period_ms,
                                  uint16_t divider_ratio);
/* 切换电量来源（外部输入／自主采样）。 */
bool power_manager_set_source(power_context_t *ctx, uint8_t source);
/* 组装 12 字节的电池电压详情载荷。 */
void power_manager_voltage_payload(const power_context_t *ctx, uint8_t payload[12]);

/* 外部输入模式下应用主控电量，自采样模式拒绝覆盖。 */
bool power_manager_apply_host_status(power_context_t *ctx,
                                     uint8_t percent,
                                     uint8_t battery_state);

#ifdef __cplusplus
}
#endif

#endif
