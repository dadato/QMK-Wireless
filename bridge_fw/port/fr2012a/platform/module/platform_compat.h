/**
  ******************************************************************************
  * @file    platform_compat.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   预编译 BLE profile 与 ctx 世界之间的兼容桥接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef PLATFORM_COMPAT_H
#define PLATFORM_COMPAT_H

#include <stdint.h>

#include "app_context.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 为预编译的 BLE profile（hid_service.c、simple_gatt_service.c）做的兼容桥。
 * 这些 profile 文件属于面向 SDK 的一层，仍然引用着几个旧版全局变量。
 * 桥接层持有那部分存储，并把其中唯一有产品含义的值（HID LED 报告）
 * 转发进 ctx 世界，这样应用逻辑就不再依赖旧符号。
 *
 * 这是刻意做的隔离：无线策略从不读这些变量，
 * 链路控制器只由 GAP 事件驱动。
 */

/**
  * @fn      platform_compat_init
  * @brief   创建接收 usb_dev.c 里 USB_IN/OUT 的桥接 OS 任务。
  * @param   None
  * @retval  None
  */
void platform_compat_init(void);

/**
  * @fn      platform_on_gatt_tx_complete
  * @brief   GATT 通知完成（来自 hid_service.c / simple_gatt_service.c）时调用，
  *          归还链路控制器一个 HID 发送信用。
  * @param   None
  * @retval  None
  * @note    没有这一步，信用池会被抽干，之后所有 HID 报告都会被丢掉。
  */
void platform_on_gatt_tx_complete(void);

/**
  * @fn      platform_compat_poll
  * @brief   轮询旧版 LED 报告存储，一有变化就转进 ctx
  *          （发 V2 的 HID_OUTPUT，同时更新 device.led_mask）。
  * @param   ctx: 系统上下文指针
  * @retval  None
  * @note    主循环每轮调用一次。
  */
void platform_compat_poll(system_context_t *ctx);

#ifdef __cplusplus
}
#endif

#endif
