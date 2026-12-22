/*
  ******************************************************************************
  * @file    usb_demo.c
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   USB module Demo.
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#include "usb_demo.h"

#include "driver_pmu.h"
#include "driver_timer.h"
#include "driver_uart_ex.h"

#include "usb_host.h"
#include "usbh_mass_storage.h"

#include "ff.h"

uint8_t StringBuffer[128];

bool ReadDeviceInfo = false;

uint32_t ConnectStatusBackup = DEVICE_IDLE;



uint8_t Buffer[1024];

FATFS USB_FATFS_Handle;

UART_HandleTypeDef LogUart;

/************************************************************************************
 * @fn      usb_demo
 *
 * @brief   usb demo
 */
void usb_demo(void)
{
    bool mount_flag = false;

    /* update uart baudRate to 2M */
    LogUart.UARTx = Uart0;
    LogUart.Init.BaudRate = 2000000;
    uart_config_baudRate(&LogUart);

    /* init usb */
    pmu_usb_pad_ctrl(true);
    
	NVIC_ClearPendingIRQ(USBMCU_IRQn);
	NVIC_SetPriority(USBMCU_IRQn, 0);
	NVIC_EnableIRQ(USBMCU_IRQn);

	usb_host_init();
    usbh_mass_storage_init();

    /* init timer0 */
    NVIC_ClearPendingIRQ(TIMER0_IRQn);
    NVIC_SetPriority(TIMER0_IRQn, 1);
    NVIC_EnableIRQ(TIMER0_IRQn);
    
    __SYSTEM_TIMER_CLK_ENABLE();
    /* timer0 1ms */
    timer_init(Timer0, 48000, TIMER_DIV_NONE);
    timer_start(Timer0);
    
	while(1)
	{
        if (ConnectStatusBackup != USB_Host_get_connect_status())
        {
            ConnectStatusBackup = USB_Host_get_connect_status();

            if (USB_Host_get_connect_status() == DEVICE_CLASS_HANDLE)
            {
                if (ReadDeviceInfo == false)
                {
                    ReadDeviceInfo = true;
                    
                    if (USB_Host_get_device_class() == DEVICE_CLASS_STORAGE_DEVICE)
                    {
                        printf("USB Host find mass storage device\r\n");
                    }

                    if (USB_Host_get_Manufacturer_String_length())
                    {
                        USB_Host_get_Manufacturer_String(StringBuffer);
                        StringBuffer[USB_Host_get_Manufacturer_String_length()] = 0;
                        
                        printf("Manufacturer: %s\r\n", StringBuffer);
                    }
                    if (USB_Host_get_Product_String_length())
                    {
                        USB_Host_get_Product_String(StringBuffer);
                        StringBuffer[USB_Host_get_Product_String_length()] = 0;
                        
                        printf("Product: %s\r\n", StringBuffer);
                    }
                    if (USB_Host_get_Serialnumber_String_length())
                    {
                        USB_Host_get_Serialnumber_String(StringBuffer);
                        StringBuffer[USB_Host_get_Serialnumber_String_length()] = 0;
                        
                        printf("Serialnumber: %s\r\n", StringBuffer);
                    }
                }
            }
            else if (ConnectStatusBackup == DEVICE_DISCONNECT)
            {
                ReadDeviceInfo = false;
                
                uint32_t error_code = USB_Host_get_error_code();
                if (error_code)
                {
                    printf("error code: %d,  ", error_code);
                    
                    if (error_code == ERROR_CODE_UNKNOWN_DEVICE)
                        printf("ERROR_CODE_UNKNOWN_DEVICE \r\n");
                }
            }
            else if (ConnectStatusBackup == DEVICE_IDLE)
            {
                if (ReadDeviceInfo)
                    ReadDeviceInfo = false;
                
                mount_flag = false;
            }
        }

        /* wait mass storage ready */
        if (usbh_msu_get_busy_status() == 0 && mount_flag == false)
        {
            mount_flag = true;

            FRESULT result = f_mount(&USB_FATFS_Handle, "USB:", 1);
            printf("f_mount result:%d\n", result);

            DIR dir;
            FILINFO fno;
            int nfile = 0, ndir = 0;
            
            if (result == 0)
            {
                result = f_opendir(&dir, "2:/");                   /* Open the directory */
                if (result == 0)
                {
                    while(1)
                    {
                        result = f_readdir(&dir, &fno);
                        if (result != FR_OK || fno.fname[0] == 0) break;
                        if (result == 0)
                        {
                            if (fno.fattrib & AM_DIR) {            /* Directory */
                                printf("   <DIR>   %s\n", fno.fname);
                                ndir++;
                            } else {                               /* File */
                                printf("%10u %s\n", fno.fsize, fno.fname);
                                nfile++;
                            }
                        }
                    }
                    printf("%d dirs, %d files.\n", ndir, nfile);
                }
                else
                {
                    printf("f_opendir err %d\n", result);
                }
                
                FIL fil;
                UINT br; 
                
                result = f_open(&fil, "2:/peripheral_demo.bin", FA_READ);
                if (result == 0)
                {
                    printf("Find file: peripheral_demo.bin, size: %d\n", f_size(&fil));
                    
                    printf("read file ");
                    while(1)
                    {
                        result = f_read(&fil, Buffer, 512, &br);
                        if (br == 0) break;
                        printf(".");
                    }
                    printf("read file end");
                }
                else
                {
                    printf("f_open err %d\n", result);
                }
                f_close(&fil);
            }
        }
	}
}

__attribute__((section("ram_code"))) void timer0_isr(void)
{
    timer_int_clear(Timer0);
    
    USB_Host_thread();
}
