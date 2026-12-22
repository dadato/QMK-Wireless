/*
  ******************************************************************************
  * @file    flash_demo.c
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2024
  * @brief   FLASH module Demo.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2024 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#include "flash_demo.h"
#include "driver_flash.h"

#include "driver_gpio.h"

#include "driver_system.h"
#include "co_printf.h"

uint8_t WBuffer[256];
uint8_t RBuffer[256];

 /************************************************************************************
 * @fn      flash_demo
 *
 * @brief   flash demo
 *
 */
void flash_demo(void)
{
    for(int i = 0; i < 256; i++)
        WBuffer[i] = i;    
    
    /* init QSPI0 CLOCK */ 
    /* qspi is used for internal flash, set its reference clock to 48MHz*/     
    __SYSTEM_QSPI_CLK_SELECT_48M();
  
    /* enable flash, Write Status Register command use 0x01*/     
    system_enable_internal_flash_q_read(0x01);  
  
    /* 
       set internal flash clock divider and mode
       0=/2; 1=/4; 2=/6; 3=/8; 4=/10; 5=/12; 6=/14; 7=/16; 8=/18
    */ 
    printf("SINGLE mode Read and Writer\r\n");    
    flash_init_controller(FLASH_RD_TYPE_SINGLE,FLASH_WR_TYPE_SINGLE);
    system_set_internal_flash_clock_div(0);

    flash_erase(0x32000, 256);
    flash_write(0x32000, 256, WBuffer);
    flash_read(0x32000, 256,  RBuffer);    
    
    for(int i = 0; i < 256; i++)
    {
        if (RBuffer[i] != WBuffer[i])
            printf("SINGLE mode err \r\n");
        RBuffer[i] = 0;
    }
    printf("SINGLE mode END\r\n");
    
    printf("DUAL mode Read and Writer\r\n");   
    flash_init_controller(FLASH_RD_TYPE_DUAL,FLASH_WR_TYPE_SINGLE);
    system_set_internal_flash_clock_div(0);

    flash_erase(0x32000, 256);
    flash_write(0x32000, 256, WBuffer);
    flash_read(0x32000, 256,  RBuffer);    
    
    for(int i = 0; i < 256; i++)
    {
        if (RBuffer[i] != WBuffer[i])
            printf("DUAL mode err \r\n");
        RBuffer[i] = 0;
    }
    printf("DUAL mode END\r\n");  
    
    printf("QUAD mode Read and Writer\r\n");   
    flash_init_controller(FLASH_RD_TYPE_QUAD,FLASH_WR_TYPE_SINGLE);
    system_set_internal_flash_clock_div(0);

    flash_erase(0x32000, 256);
    flash_write(0x32000, 256, WBuffer);
    flash_read(0x32000, 256,  RBuffer);    
    
    for(int i = 0; i < 256; i++)
    {
        if (RBuffer[i] != WBuffer[i])
            printf("QUAD mode err \r\n");
        RBuffer[i] = 0;
    }
    printf("QUAD mode END\r\n");    

    while(1);
}
