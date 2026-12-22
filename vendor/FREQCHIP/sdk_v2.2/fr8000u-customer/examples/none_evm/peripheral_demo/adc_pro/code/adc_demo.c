/*
  ******************************************************************************
  * @file    adc_demo.c
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   ADC module Demo.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#include "adc_demo.h"

#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_adc.h"
#include "driver_dma.h"
#include "driver_adc_pro.h"

#include "co_printf.h"                                 
#include "co_log.h"

uint16_t ADCBuffer[50];

/************************************************************************************
 * @fn      adc_demo
 *
 * @brief   adc demo
 *
 * @param   fe_Demo: demo select. 

 */
void adc_demo(enum_ADC_Demo_t fe_Demo)
{
    GPIO_InitTypeDef    GPIO_Handle;
    saradc_InitConfig_t saradc_InitConfig;
    saradc_LoopConfig_t LoopConfig;
    saradc_ChannelConfig_t ChannelConfig;

    __SYSTEM_ADC_CLK_ENABLE();
    
    switch(fe_Demo)
    {
        /* single-channel conversion */
        case ADC_SINGLE_CHANNEL:
        {
            /* set adc IO func */
            GPIO_Handle.Pin       = GPIO_PIN_0;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_D, &GPIO_Handle);
            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_IOLDO;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 1;
            LoopConfig.loop_interval_mode = SARADC_INTVL_DISABLE;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_0;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);
            
            saradc_loop_convert_start();

            while(1)
            {
                if (saradc_get_channel_valid_status(SARADC_CHANNEL_0))
                {
                    co_printf("ADC conversion value = %d \r\n", __SARADC_GET_CHANNEL_DATA(SARADC_CHANNEL_0));
                }
            }
        }

        case ADC_SINGLE_CHANNEL_FIFO:
        {
            /* set adc IO func */
            GPIO_Handle.Pin       = GPIO_PIN_0;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_D, &GPIO_Handle);
            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_IOLDO;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);

            /* loop config */
            LoopConfig.loop_max_channel      = 1;
            LoopConfig.loop_interval_mode    = SARADC_INTVL_DISABLE;
            LoopConfig.loop_FIFO_enable      = SARADC_FUNC_ENABLE;   
            LoopConfig.loop_FIFO_channel_sel = SARADC_CHANNEL_0;
            LoopConfig.loop_FIFO_almost_threshold = 30;
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_0;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);
            
            saradc_loop_convert_start();

            while(1)
            {
                if (saradc_get_int_raw_status()&SARADC_INT_RAW_STS_FIFO_ALMOST_FULL)
                {
                    uint16_t FIFO_Count = saradc_get_fifo_count();
                    saradc_get_fifo_data(ADCBuffer, FIFO_Count);
                    printf("FIFO:%d | ", FIFO_Count);
                    
                    for (int i = 0; i < FIFO_Count; i++)
                    {
                        co_printf("%04d,", ADCBuffer[i]);
                    }
                    printf("\n");
                }
            }
        }
        
        /* Multi-channel conversion */
        case ADC_MULTI_CHANNEL:
        {
            /* set adc IO func */
            GPIO_Handle.Pin       = 0XFF;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_D, &GPIO_Handle);

            GPIO_Handle.Pin       = GPIO_PIN_0|GPIO_PIN_1;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_C, &GPIO_Handle);
            
            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_IOLDO;
            saradc_InitConfig.saradc_clock_div      = 200;
            saradc_InitConfig.saradc_sampling_cycle = 10;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 10;
            LoopConfig.loop_interval_mode = SARADC_INTVL_MODE1;
            LoopConfig.loop_interval_len  = 500;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_0;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);
            
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_1;
            saradc_channel_config(SARADC_CHANNEL_1, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_2;
            saradc_channel_config(SARADC_CHANNEL_2, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_3;
            saradc_channel_config(SARADC_CHANNEL_3, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_4;
            saradc_channel_config(SARADC_CHANNEL_4, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_5;
            saradc_channel_config(SARADC_CHANNEL_5, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_6;
            saradc_channel_config(SARADC_CHANNEL_6, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_7;
            saradc_channel_config(SARADC_CHANNEL_7, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTC_0;
            saradc_channel_config(SARADC_CHANNEL_8, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTC_1;
            saradc_channel_config(SARADC_CHANNEL_9, &ChannelConfig);
            
            saradc_loop_convert_start();

            while(1)
            {
                while(!(__SARADC_GET_INT_RAW_STATUS() & SARADC_INT_RAW_STS_LOOP));
                __SARADC_CLR_INT_STATUS(SARADC_INT_RAW_STS_LOOP);

                for (int i = 0; i < 10; i++)
                {
                    co_printf("CH%d= %4d |", i, __SARADC_GET_CHANNEL_DATA(i));
                }
                printf("\r\n");
            }
        }
        
        case ADC_MULTI_CHANNEL_INT:
        {
            /* set adc IO func */
            GPIO_Handle.Pin       = 0XFF;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_D, &GPIO_Handle);

            GPIO_Handle.Pin       = GPIO_PIN_0|GPIO_PIN_1;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_C, &GPIO_Handle);

            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_IOLDO;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 10;
            LoopConfig.loop_interval_mode = SARADC_INTVL_MODE1;
            LoopConfig.loop_interval_len  = 200;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_0;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);
            
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_1;
            saradc_channel_config(SARADC_CHANNEL_1, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_2;
            saradc_channel_config(SARADC_CHANNEL_2, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_3;
            saradc_channel_config(SARADC_CHANNEL_3, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_4;
            saradc_channel_config(SARADC_CHANNEL_4, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_5;
            saradc_channel_config(SARADC_CHANNEL_5, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_6;
            saradc_channel_config(SARADC_CHANNEL_6, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_7;
            saradc_channel_config(SARADC_CHANNEL_7, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTC_0;
            saradc_channel_config(SARADC_CHANNEL_8, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTC_1;
            saradc_channel_config(SARADC_CHANNEL_9, &ChannelConfig);
            
            saradc_loop_convert_start();
            
            saradc_int_enable(SARADC_INT_EN_LOOP);
            NVIC_EnableIRQ(ADC_IRQn);

            while(1)
            {

            }
        }
        
        /* 1/4VBAT measure */
        case ADC_1_4VBAT:
        {
            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_INTERNAL_1P2V;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 1;
            LoopConfig.loop_interval_mode = SARADC_INTVL_DISABLE;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_VBAT;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);

            saradc_vbat_measure_enable();
            
            saradc_loop_convert_start();

            while(1)
            {
                if (saradc_get_channel_valid_status(SARADC_CHANNEL_0))
                {
                    co_printf("ADC conversion value = %d \r\n", __SARADC_GET_CHANNEL_DATA(SARADC_CHANNEL_0));
                }
            }
        }
        
        /* VBE measure */
        case ADC_VBE:
        {
            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_INTERNAL_1P2V;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 1;
            LoopConfig.loop_interval_mode = SARADC_INTVL_DISABLE;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_DIFFERENTIAL;
            ChannelConfig.ch_map_p = ADC_CH_MAP_VBEP;      
            ChannelConfig.ch_map_n = ADC_CH_MAP_VBEN;              
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);

            saradc_vbe_measure_enable();
            
            saradc_loop_convert_start();

            while(1)
            {
                if (saradc_get_channel_valid_status(SARADC_CHANNEL_0))
                {
                    co_printf("ADC conversion value = %d \r\n", __SARADC_GET_CHANNEL_DATA(SARADC_CHANNEL_0));
                }
            }
        }
        
        case ADC_WDT:
        {
            /* set adc IO func */
            GPIO_Handle.Pin       = 0XFF;
            GPIO_Handle.Mode      = GPIO_MODE_INPUT;
            GPIO_Handle.Pull      = GPIO_NOPULL;
            gpio_init(GPIO_D, &GPIO_Handle);

            /* saradc init */
            saradc_InitConfig.saradc_reference      = SARADC_REF_IOLDO;
            saradc_InitConfig.saradc_clock_div      = 2;
            saradc_InitConfig.saradc_sampling_cycle = 15;
            saradc_init(&saradc_InitConfig);
            /* loop config */
            LoopConfig.loop_max_channel   = 10;
            LoopConfig.loop_interval_mode = SARADC_INTVL_MODE1;
            LoopConfig.loop_interval_len  = 200;
            LoopConfig.loop_FIFO_enable   = SARADC_FUNC_DISABLE;        
            saradc_loop_config(&LoopConfig);
            /* channel config */
            ChannelConfig.ch_mode = SARADC_CH_MODE_SINGLE;
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_0;         
            ChannelConfig.ch_voltage_divider = SARADC_VOLTAGE_DIVIDER_BYPASS;
            ChannelConfig.ch_source_follower_en = SARADC_FUNC_DISABLE;
            saradc_channel_config(SARADC_CHANNEL_0, &ChannelConfig);
            
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_1;
            saradc_channel_config(SARADC_CHANNEL_1, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_2;
            saradc_channel_config(SARADC_CHANNEL_2, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_3;
            saradc_channel_config(SARADC_CHANNEL_3, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_4;
            saradc_channel_config(SARADC_CHANNEL_4, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_5;
            saradc_channel_config(SARADC_CHANNEL_5, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_6;
            saradc_channel_config(SARADC_CHANNEL_6, &ChannelConfig);
            ChannelConfig.ch_map_p = ADC_CH_MAP_PORTD_7;
            saradc_channel_config(SARADC_CHANNEL_7, &ChannelConfig);

            saradc_loop_convert_start();

            saradc_WdtConfig_t WdtConfig;
            WdtConfig.saradc_WDT_mode = SARADC_WDT_MODE1;
            WdtConfig.saradc_WDT_monitor_channel = SARADC_WDT_MONITOR_CH0 | SARADC_WDT_MONITOR_CH1 | SARADC_WDT_MONITOR_CH2;
            WdtConfig.saradc_WDT_trigger_threshold = 2;
            WdtConfig.saradc_WDT_min_limit = 0;
            WdtConfig.saradc_WDT_max_limit = 600;
            saradc_wdt_config(SARADC_WDT0, &WdtConfig);
            saradc_wdt_enable(SARADC_WDT0);
            
            while(1)
            {
                
                if (__SARADC_GET_INT_RAW_STATUS() & SARADC_INT_RAW_STS_WDT0)
                {
                    __SARADC_CLR_INT_STATUS(SARADC_INT_STS_CLR_WDT0);
                    co_printf("WDT0 \r\n");
                }
            }
        }
    }
}

void adc_isr(void)
{
    saradc_int_status_clear(SARADC_INT_STS_CLR_LOOP);
    
    for (int i = 0; i < 10; i++)
    {
        co_printf("CH%d= %4d |", i, __SARADC_GET_CHANNEL_DATA(i));
    }
    printf("\r\n");
}
