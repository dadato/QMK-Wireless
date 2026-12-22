/*
  ******************************************************************************
  * @file    rgb_demo.c
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   RGB module Demo.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#include "rgb_demo.h"

#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_dma.h"
#include "driver_rgb.h"

#include "co_printf.h"
#include "co_log.h"

#include "stdio.h"
#include "stdint.h"
#include "stdbool.h"
#include <string.h>

#include "ble_stack.h"
#include "plf.h"

GPIO_InitTypeDef GPIO_Handle;
RGB_InitTypeDef RGB_Init;
DMA_HandleTypeDef dma_handle;
uint16_t WBuffer[480];
/************************************************************************************
 * @fn      rgb_demo
 *
 * @brief   rgb demo
 *
 * @param   fe_Demo: demo select. 

 */
void rgb_demo(enum_RGB_Demo_t fe_Demo)
{
    __SYSTEM_IF8080_CLK_ENABLE();
    __SYSTEM_DMA_CLK_ENABLE();
    
    for(int i = 0; i < 480; i++)
    {  
        WBuffer[i] = 0xFFFF;
    }    
    
    switch(fe_Demo)
    {
        case RGB_INTERACTION:
        {
            printf("RGB demo: Interaction Start \r\n");
            
            /* RGB io init */ 
            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = 0xFF;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_B, &GPIO_Handle);
            
            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = 0xFF;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_C, &GPIO_Handle);   

            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_2 | GPIO_PIN_3;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_A, &GPIO_Handle); 

            /* RGB Interaction Init */
            RGB_Init.RGB_OUT_FORMAT_SELECT = RGB565_OUT;
            RGB_Init.RGB_IN_FORMAT_SELECT  = RGB565_IN;
            RGB_Init.HBP  = 200;
            RGB_Init.HFP  = 160;
            RGB_Init.VBP  = 20;   
            RGB_Init.VFP  = 20;
            RGB_Init.HSPW = 8;
            RGB_Init.VSPW = 8;    
            RGB_Init.HRES = 60; 
            RGB_Init.VRES = 1;  
            rgb_init(&RGB_Init);            

            /* RGB_CLK =  (PER_CLK_RGB / 5*2) */
            __RGB_SET_PIXEL_CLK_DIV(12);
           
            /* Send 4 Frames of data */             
            rgb_write_data(&RGB_Init,WBuffer,60 * 8);   
            
            printf("RGB demo end\r\n");       
            while(1);

        }break;

        case RGB_INTERACTION_DMA:
        {
            printf("RGB demo: Interaction with DMA Start \r\n");            

            /* RGB io init */ 
            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = 0xFF;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_B, &GPIO_Handle);
            
            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = 0xFF;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_C, &GPIO_Handle);   

            GPIO_Handle.Alternate = GPIO_FUNCTION_D;
            GPIO_Handle.Mode      = GPIO_MODE_AF_PP;
            GPIO_Handle.Pin       = GPIO_PIN_6 | GPIO_PIN_7 | GPIO_PIN_2 | GPIO_PIN_3;
            GPIO_Handle.Pull      = GPIO_PULLUP;
            gpio_init(GPIO_A, &GPIO_Handle); 

            /* RGB Interaction Init */
            RGB_Init.RGB_OUT_FORMAT_SELECT = RGB565_OUT;
            RGB_Init.RGB_IN_FORMAT_SELECT  = RGB565_IN;
            RGB_Init.HBP  = 200;
            RGB_Init.HFP  = 160;
            RGB_Init.VBP  = 20;   
            RGB_Init.VFP  = 20;
            RGB_Init.HSPW = 8;
            RGB_Init.VSPW = 8;    
            RGB_Init.HRES = 60; 
            RGB_Init.VRES = 1;  
            rgb_init(&RGB_Init);            

            /* RGB_CLK =  (PER_CLK_RGB / 5*2) */
            __RGB_SET_PIXEL_CLK_DIV(12);
            
            __RGB_DMA_ENABLE();
            __RGB_ENABLE();
            
            /* DMA Init */
            dma_handle.Channel                    = DMA_Channel0;
            dma_handle.Init.Data_Flow             = DMA_M2P_DMAC;
            dma_handle.Init.Request_ID            = 0;
            dma_handle.Init.Source_Master_Sel     = DMA_AHB_MASTER_2;
            dma_handle.Init.Desination_Master_Sel = DMA_AHB_MASTER_1;
            dma_handle.Init.Source_Inc            = DMA_ADDR_INC_INC;
            dma_handle.Init.Desination_Inc        = DMA_ADDR_INC_NO_CHANGE;
            dma_handle.Init.Source_Width          = DMA_TRANSFER_WIDTH_16;
            dma_handle.Init.Desination_Width      = DMA_TRANSFER_WIDTH_16;
            dma_init(&dma_handle);        

            dma_start(&dma_handle, (uint32_t)WBuffer, (uint32_t)&RGB->TX_FIFO, 512, DMA_BURST_LEN_1, DMA_BURST_LEN_1);
            while(!dma_get_tfr_Status(DMA_Channel0));
            dma_clear_tfr_Status(DMA_Channel0);

            printf("RGB demo: Interaction with DMA end \r\n");
        }break;
    }
}
