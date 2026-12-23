/**
  ******************************************************************************
  * @file    platform_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   系统上下文的全局访问器与 SDK 适配层接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef PLATFORM_CONTEXT_H
#define PLATFORM_CONTEXT_H

#include "app_context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 整个固件里唯一的全局变量。它存在的唯一原因是：
 * SDK 注册 GAP／UART 回调时用的是固定签名，没法携带上下文指针。
 * 所有应用层／领域层模块都是显式接收 ctx，
 * 只有 SDK 适配层会通过这个访问器反查回来。
 */

/**
  * @fn      platform_get_context
  * @brief   取得整个固件唯一的全局系统上下文。
  * @param   None
  * @retval  系统上下文指针；适配层尚未绑定时为 NULL
  * @note    它存在的唯一原因是：SDK 注册 GAP／UART 回调时用的是固定签名，
  *          没法携带上下文指针。所有应用层／领域层模块都是显式接收 ctx，
  *          只有 SDK 适配层会通过这个访问器反查回来。
  */
system_context_t *platform_get_context(void);

/**
  * @fn      app_get_context
  * @brief   取得组装根的持有者。
  * @param   None
  * @retval  系统上下文指针
  * @note    该持有者定义在 app_main.c。
  */
system_context_t *app_get_context(void);

/**
  * @fn      platform_adapter_init
  * @brief   初始化 SDK 适配层（GAP 回调、定时器）。
  * @param   None
  * @retval  None
  * @note    不碰 ctx。
  */
void platform_adapter_init(void);

/**
  * @fn      platform_adapter_bind
  * @brief   绑定 SDK 回调要用的根上下文。
  * @param   ctx: 系统上下文指针
  * @retval  None
  * @note    由 app_init 调用一次。
  */
void platform_adapter_bind(system_context_t *ctx);

/**
  * @fn      platform_services_ready
  * @brief   查询所有 GATT 服务是否已注册完成。
  * @param   None
  * @retval  true 表示协议栈已报出 GAP_EVT_ALL_SVC_ADDED
  * @note    在这之前 gap_start_advertising() 会被静默忽略，
  *          所以 BLE 后端不能提前广播 —— 提前调用的话这个调用会凭空消失，
  *          直到扫描发现空中什么都没有才会有人察觉。
  */
bool platform_services_ready(void);

/**
  * @fn      platform_deep_sleep_enter
  * @brief   进入 MCU 深度睡眠，主控通过协议 UART RX 唤醒后返回。
  * @param   None
  * @retval  true 表示确实进入并完成了一次睡眠；
  *          false 表示协议栈未在超时内空闲
  * @note    进入前会关闭看门狗，唤醒钩子中恢复时钟、UART 与看门狗。
  */
bool platform_deep_sleep_enter(void);

#ifdef __cplusplus
}
#endif

#endif
