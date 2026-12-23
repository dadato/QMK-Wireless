/**
  ******************************************************************************
  * @file    wdt_demo.h
  * @author  FreqChip Firmware Team / QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   看门狗示例模块头文件：声明看门狗模式枚举与导出函数。
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */
#ifndef __WDT_DEMO_H__
#define __WDT_DEMO_H__

#include <stdint.h>
#include <stdbool.h>

/* WDT demo select */
/**
  * @brief  看门狗演示模式选择。
  * @note   WDT_WITHOUT_INTERRUPT：倒计数归零后不产生中断，直接进入超时复位流程；
  *         WDT_WITH_INTERRUPT：倒计数归零先触发 PMU_WDT 中断，再进入超时流程。
  */
typedef enum
{
	WDT_WITHOUT_INTERRUPT,
	WDT_WITH_INTERRUPT,
}enum_WDT_Demo_t;

/* Exported functions --------------------------------------------------------*/

/**
  * @fn      wdt_demo
  * @brief   按指定模式配置看门狗。
  * @param   fe_Demo: 看门狗模式
  * @retval  None
  */
void wdt_demo(enum_WDT_Demo_t fe_Demo);

#endif
