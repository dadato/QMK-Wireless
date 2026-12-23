/**
  ******************************************************************************
  * @file    app_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧模组应用层的系统上下文定义。
  *          把 HAL、设备状态、链路、电源与协议 UART 五个子上下文聚合成唯一的
  *          system_context_t，供应用层与各下层模块共享同一份状态。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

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

/**
  * @brief  系统上下文：固件运行期唯一的状态聚合体，由 app_main.c 静态持有。
  */
typedef struct {
    hal_context_t hal;                  /*!< 硬件抽象层函数表，指向具体平台的实现 */
    device_state_t device;              /*!< 设备可见状态：模式、通道、链路、电量与指示灯掩码 */
    link_context_t link;                /*!< 无线链路上下文：广播/连接、待发报告与 USB 配置同步 */
    power_context_t power;              /*!< 电源上下文：电量采样、充电检测与电量来源选择 */
    uart_link_context_t uart_link;      /*!< 与主控通信的协议 UART 上下文（收发、重传与解码） */
    uint32_t last_status_publish_ms;    /*!< 上一次周期性 STATUS 上报的时刻，单位 ms */
    bool is_initialized;                /*!< 接线完成标志；为 false 时 GAP 适配层会丢弃事件 */
} system_context_t;

/**
  * @brief  初始化各层并完成依赖接线，必须在 app_run 之前调用一次
  * @param  ctx: 待初始化的系统上下文，存储由调用方提供
  * @retval None
  */
void app_init(system_context_t *ctx);

/**
  * @brief  进入应用主循环，负责协议收发、周期节拍与延迟动作（不返回）
  * @param  ctx: 已初始化的系统上下文
  * @retval None
  */
void app_run(system_context_t *ctx);

/**
  * @brief  投递一条应用事件给应用层处理
  * @param  ctx: 系统上下文
  * @param  event: 待处理的应用事件
  * @retval None
  */
void app_publish_event(system_context_t *ctx, const app_event_t *event);

/**
  * @brief  处理一条应用事件，处理结果只用于生成 ACK 应答
  * @param  ctx: 系统上下文
  * @param  event: 待处理的应用事件
  * @retval None
  */
void app_process_event(system_context_t *ctx, const app_event_t *event);

/**
  * @brief  接收接收器经桥链路上报的 PC 挂起/恢复状态：0=awake，1=suspend
  * @param  state: 主机电源状态，非 0 一律按 suspend 处理
  * @retval None
  * @note   本函数只登记待发状态，PROTOCOL_V2_EVT_HOST_POWER_CHANGED 由周期任务发出。
  */
void app_on_host_power(uint8_t state);

#endif
