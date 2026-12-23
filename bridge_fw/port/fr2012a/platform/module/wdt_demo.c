/**
  ******************************************************************************
  * @file    wdt_demo.c
  * @author  FreqChip Firmware Team / QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   看门狗模块示例：演示带中断与不带中断两种看门狗配置方式。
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
#include "wdt_demo.h"

#include "driver_pmu.h"
#include "driver_wdt.h"

#include "co_printf.h"
#include "co_log.h"

#include "ble_stack.h"

/* 看门狗配置句柄，供 wdt_init() 使用。 */
wdt_Init_t wdt_handle;

/**
  * @fn      wdt_demo
  * @brief   按指定模式配置看门狗（不带中断 / 带中断）。
  * @param   fe_Demo: 看门狗模式，WDT_WITHOUT_INTERRUPT 或 WDT_WITH_INTERRUPT
  * @retval  None
  * @note    计时源为 32K 时钟，WdtCount 设为 32000*5 即 5 秒超时；
  *          若不在超时前调用 wdt_Refresh()，系统将被复位。
  */
void wdt_demo(enum_WDT_Demo_t fe_Demo)
{
    co_printf("this is wdt_demo \r\n");
    
    switch (fe_Demo)
    {
        case WDT_WITHOUT_INTERRUPT:
        {
            /*
                brief description:
                First, The watchdog count decrement to 0. 
                And then the Timeout decrement to 0.
                If wdt_Refresh is not called, the system will reset.
            */
            wdt_handle.IRQ_Enable = WDT_IRQ_DISABLE;
            wdt_handle.Timeout    = 0xFF;
            wdt_handle.WdtCount   = 32000 * 5;     // 32K, timeout 5s
            wdt_init(wdt_handle);
        }break;
        
        case WDT_WITH_INTERRUPT:
        {
            /*
                brief description:
                First, The watchdog count decrement to 0 trigger PMU_WDT interrupt. 
                And then the Timeout decrement to 0.
                If wdt_Refresh is not called, the system will reset.
            */
            wdt_handle.IRQ_Enable = WDT_IRQ_ENABLE;
            wdt_handle.Timeout    = 0xFF;
            wdt_handle.WdtCount   = 32000 * 5;     // 32K, timeout 5s
            wdt_init(wdt_handle);

            /* wdt interrupt enable */
            pmu_enable_isr(PMU_WTD_INT_EN);
        }break;
        
        default: break;
    }


//    while(1);
}
