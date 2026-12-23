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
system_context_t *platform_get_context(void);

/* 组装根的持有者，定义在 app_main.c。 */
system_context_t *app_get_context(void);

/* 初始化 SDK 适配层（GAP 回调、定时器）。不碰 ctx。 */
void platform_adapter_init(void);

/* 绑定 SDK 回调要用的根上下文（由 app_init 调用一次）。 */
void platform_adapter_bind(system_context_t *ctx);

/*
 * 协议栈报出 GAP_EVT_ALL_SVC_ADDED 之后为真，即所有 GATT 服务都已注册。
 * 在这之前 gap_start_advertising() 会被静默忽略，
 * 所以 BLE 后端不能提前广播 —— 提前调用的话这个调用会凭空消失，
 * 直到扫描发现空中什么都没有才会有人察觉。
 */
bool platform_services_ready(void);

/*
 * 进入 MCU 深度睡眠，主控通过协议 UART RX 唤醒后返回。
 * 返回 true 表示确实进入并完成了一次睡眠；false 表示协议栈未在超时内空闲。
 * 进入前会关闭看门狗，唤醒钩子中恢复时钟、UART 与看门狗。
 */
bool platform_deep_sleep_enter(void);

#ifdef __cplusplus
}
#endif

#endif
