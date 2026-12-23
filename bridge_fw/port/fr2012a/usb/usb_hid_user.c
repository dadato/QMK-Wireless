/**
  ******************************************************************************
  * @file    usb_hid_user.c
  * @author  QMK-Wireless（原始版本 FreqChip Firmware Team）
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   USB HID 设备层实现：复合 HID 描述符表、EP0 类请求处理、
  *          数据端点 ISR 分发与端点 FIFO 布局配置。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * Copyright (c) 2021 FreqChip. All rights reserved.
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 使用示例：
  *
  *    int main(void)
  *    {
  *        NVIC_ClearPendingIRQ(USBMCU_IRQn);
  *        NVIC_SetPriority(USBMCU_IRQn, 0);
  *        NVIC_EnableIRQ(USBMCU_IRQn);
  *
  *        usb_device_init();
  *        usb_hid_init();
  *
  *        // Wait for other initialization of the MCU
  *
  *        usb_DP_Pullup_Enable();
  *
  *        while(1)
  *        {
  *            usb_hid_send_report();
  *        }
  *    }
  ******************************************************************************
  */
#include "plf.h"
#include "usb_hid_user.h"
#include "usb_hid_ota.h"
#include "driver_uart.h"
#include "sys_utils.h"

#include "os_task.h"


/* 厂商兼容接口的暂存区：鼠标 4B，键盘为旧式 8B 6KRO；
 * 桥应用走自有队列和 RID8 NKRO，不会自动把此处旧键盘暂存区转换成 NKRO。 */
uint8_t HID_Mouse_Report[REPORT0_LENGTH];
uint8_t HID_Keyboard_Report[REPORT1_LENGTH];

/* 主机 LED 状态（HID SET_REPORT，键盘 RID=8 的 1B 输出报表）。
 * 由接收器 poll 周期取走并通过 BLE 链路转发给键盘模组。 */
static volatile uint8_t s_led_state;
static volatile uint8_t s_led_changed;

/* 无参数；返回最近一次 SET_REPORT 数据首字节（LED 位掩码），不清变更标志。 */
/* ---------------------------- LED 状态读取接口 ---------------------------- */
/**
  * @fn      usb_hid_led_state
  * @brief   读取最近一次 SET_REPORT 收到的 LED 位掩码。
  * @param   None
  * @retval  最近一次 LED 数据首字节（bit0 Num / bit1 Caps / bit2 Scroll ...）
  * @note    不清变更标志，主循环应配合 usb_hid_take_led_change 使用。
  */
uint8_t usb_hid_led_state(void)
{
    return s_led_state;
}

/* 无参数；读取并清零变更标志，返回 0/1；读取与清零并非关中断原子交换。 */
/**
  * @fn      usb_hid_take_led_change
  * @brief   读取并清零 LED 变更标志。
  * @param   None
  * @retval  1 表示自上次调用以来 LED 状态发生过变化，0 表示无变化
  * @note    读取与清零并非关中断原子交换，极端并发下可能漏报一次变化。
  */
uint8_t usb_hid_take_led_change(void)
{
    uint8_t changed = s_led_changed;

    s_led_changed = 0u;
    return changed;
}

/* USB 设备描述符 18B：USB2.0，EP0 最大包 64B；[8..9]=VID 0x3A27，
 * [10..11]=BOOT 默认 PID 0xFFC0（小端）；APP 在 bridge_usb_fr2012a_init
 * 中会从 bridge_cfg 覆盖 VID/PID（默认 0x3A27/0xFFC1）。
 * [14/15/16]=厂商/产品/序列号索引 1/2/0。
 * 序列号索引为 0，即使下方注册了序列号字符串，设备描述符也未引用它。 */
const uint8_t USB_HID_DeviceDesc[] =
{
    0x12,    /* bLength */
    0x01,    /* bDescriptorType */
    0x00,    /* bcdUSB */
    0x02,
    0x00,    /* bDeviceClass */
    0x00,    /* bDeviceSubClass */
    0x00,    /* bDeviceProtocol */
    0x40,    /* bMaxPacketSize */
    0x27,    /* idVendor */
    0x3A,    /* idVendor */
    0xC0,    /* idProduct */
    0xFF,    /* idProduct */
    0x00,    /* bcdDevice 低字节：与下一字节组成0x2000 */
    0x20,
    0x01,    /* Index of manufacturer string */
    0x02,    /* Index of product string */
    0x00,    /* Index of serial number string */
    0x01,    /* bNumConfigurations */
};


/* HID device report Descriptor */

/* 各报表描述符数组 [0] 是本地长度前缀，不属于发给主机的 HID 描述符。
 * 接口0/EP1 IN：无 RID，4B=[8 个按钮位, X, Y, 滚轮]；后三字节为
 * 有符号相对量（-128..127），按钮为绝对位；MOUSE_RID 宏并未用于此描述符。 */
uint8_t USB_HID_Mouse_ReportDesc[] = {
    46,
    0x05,0x01, 0x09,0x02, 0xA1,0x01, 0x09,0x01, 0xA1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x08, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x08, 0x81,0x02,
    0x05,0x01, 0x09,0x30, 0x09,0x31, 0x09,0x38,
    0x15,0x80, 0x25,0x7F, 0x75,0x08, 0x95,0x03, 0x81,0x06,
    0xC0,0xC0
};

/* 接口1/EP2 IN 按 RID 复用：RID8 的 17B=[8, 修饰键, usage4..123 位图15B]；
 * RID1 的 2B=[1, bit0电源/bit1休眠/bit2唤醒，其余填充]；
 * RID2 的 3B=[2, 消费者 usage 低字节, 高字节]（范围 0..0x7FFF）。
 * RID8 输出定义 1B：Num/Caps/Scroll/Compose/Kana 占 bit0..4，bit5..7 填充。
 * 虽接口宣称 Boot，SET_PROTOCOL 仅记录值，不会切换成 Boot 6KRO 报表格式。 */
uint8_t USB_HID_Keyboard_ReportDesc[] = {
    101,
    0x05,0x01, 0x09,0x06, 0xA1,0x01, 0x85,KB_RID,
    0x05,0x07, 0x19,0xE0, 0x29,0xE7, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x08, 0x81,0x02,
    0x19,0x04, 0x29,0x7B, 0x95,0x78, 0x81,0x02,
    0x05,0x08, 0x19,0x01, 0x29,0x05, 0x95,0x05, 0x91,0x02,
    0x95,0x03, 0x91,0x03, 0xC0,
    0x05,0x01, 0x09,0x80, 0xA1,0x01, 0x85,ACPI_RID,
    0x19,0x81, 0x29,0x83, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x03, 0x81,0x02,
    0x75,0x05, 0x95,0x01, 0x81,0x01, 0xC0,
    0x05,0x0C, 0x09,0x01, 0xA1,0x01, 0x85,CONSUMER_RID,
    0x19,0x00, 0x2A,0xFF,0x7F, 0x15,0x00, 0x26,0xFF,0x7F,
    0x75,0x10, 0x95,0x01, 0x81,0x00, 0xC0
};

/* HID device report Descriptor */
//uint8_t USB_HID_Custom_ReportDesc[] = 
//{
//    17*2-1,          /* Length */
////    0x05, 0x01,
////    0x09, 0x00,//custom
////    0xA1, 0x01,
////    0x15, 0x00,
////    0x25, 0xff,// 0~0xff
////    0x19, 0x01,
////    0x29, 0x08,
////    0x95, 0x40,
////    0x75, 0x08,
////    0x81, 0x02,
////    0x19, 0x01,
////    0x29, 0x08,
////    0x91, 0x02,
////    0xC0,
//    0x06, 0x01, 0xFF,   // Usage Page = 0xFF00 (Vendor Defined Page 1)
//    0x09, 0x01,         // Usage (Vendor Usage 1)
//    0xA1, 0x01,         // Collection (Application)
//    0x15, 0x00,         // Logical Minimum (data bytes in the report may have minimum value = 0x00)
//    0x26, 0xFF, 0x00,   // Logical Maximum (data bytes in the report may have maximum value = 0x00FF = unsigned 255)
//  	0x09, 0x20,		      //Vendor Usage
//		0x75, 0x08,          //Report Size(8)
//		0x95, 0x40,		      //Report Count(64)
//    // an "Input", "Output", or "Feature" item)
//    0x81, 0x02,         // Input (Data, Array, Abs): Instantiates input packet fields based on the
//  	0x09, 0x21,		      //Vendor Usage
//		0x95, 0x40,		      //Report Count(64)
//    0x91, 0x02,         // Output (Data, Array, Abs): Instantiates output packet fields. Uses same
//  	0x09, 0x22,		      //Vendor Usage
//		0x95, 0x08,		      //Report Count(8)
//		0xb1, 0x02,		      //Feature(Data, Variable, Relative)
//    0xC0                // End Collection	
//};
/* HID device report Descriptor */
#ifdef BRIDGE_FR_BOOT_BUILD
/* BOOT 沿用 0x01/0x00 + 64B：HID OTA 收发 64B 报表，不能改长度。 */
uint8_t USB_HID_custom_ReportDesc[] = 
{
    0x1D,          /* Length */

    0x05, 0x01,
    0x09, 0x00,//custom
    0xA1, 0x01,
    0x15, 0x00,
    0x26, 0xFF, 0x00,// 0~0xff
    0x19, 0x01,
    0x29, 0x08,
    0x95, 0x40,
    0x75, 0x08,
    0x81, 0x02,

    0x19, 0x01,
    0x29, 0x08,
    0x91, 0x02,

    0xC0,
};
#else
/* 接口2/EP3：VIA 标准 Raw HID 通道，Usage Page 0xFF60 / Usage 0x61，
 * 无 RID，IN/OUT 各 32 个 8bit 字节（QMK RAW_EPSIZE）。VIA 桌面/网页
 * 只枚举该 usage，改前用 0x01/0x00+64B 会被过滤掉，识别不到设备。
 * OUT 由主机发 32B VIA 报表（兼容历史 64B 补零包），IN 回传无线 32B。 */
uint8_t USB_HID_custom_ReportDesc[] = 
{
    0x22,          /* Length */

    0x06, 0x60, 0xFF,  /* Usage Page (Vendor 0xFF60) */
    0x09, 0x61,        /* Usage (0x61) */
    0xA1, 0x01,        /* Collection (Application) */
    0x09, 0x62,        /*   Usage (0x62) */
    0x15, 0x00,
    0x26, 0xFF, 0x00, /*   0~0xff */
    0x95, 0x20,        /*   Report Count 32 */
    0x75, 0x08,        /*   Report Size 8 */
    0x81, 0x02,        /*   Input */
    0x09, 0x63,        /*   Usage (0x63) */
    0x15, 0x00,
    0x26, 0xFF, 0x00,
    0x95, 0x20,
    0x75, 0x08,
    0x91, 0x02,        /*   Output */
    0xC0,
//	33,
//    0x06, 0x01, 0xFF,   // Usage Page = 0xFF00 (Vendor Defined Page 1)
//    0x09, 0x01,         // Usage (Vendor Usage 1)
//    0xA1, 0x01,         // Collection (Application)
//    0x15, 0x00,         // Logical Minimum (data bytes in the report may have minimum value = 0x00)
//    0x26, 0xFF, 0x00,   // Logical Maximum (data bytes in the report may have maximum value = 0x00FF = unsigned 255)
//  	0x09, 0x20,		      //Vendor Usage
//		0x75, 0x08,          //Report Size(8)
//		0x95, 0x40,		      //Report Count(64)
//    // an "Input", "Output", or "Feature" item)
//    0x81, 0x02,         // Input (Data, Array, Abs): Instantiates input packet fields based on the
//  	0x09, 0x21,		      //Vendor Usage
//		0x95, 0x40,		      //Report Count(64)
//    0x91, 0x02,         // Output (Data, Array, Abs): Instantiates output packet fields. Uses same
//  	0x09, 0x22,		      //Vendor Usage
//		0x95, 0x08,		      //Report Count(8)
//		0xb1, 0x02,		      //Feature(Data, Variable, Relative)
//    0xC0                // End Collection		
};
#endif

/* 接口3/EP4：厂商 Usage Page 实际为 0xFF01，无 RID，IN/OUT 各64B，Feature 8B。
 * 应用桥响应使用 IN；本文件未处理 EP4 OUT，也未实现 Feature GET/SET 数据通道。 */
uint8_t HIDReportDesc3 [] = 
{
	33,
    0x06, 0x01, 0xFF,   // Usage Page = 0xFF00 (Vendor Defined Page 1)
    0x09, 0x01,         // Usage (Vendor Usage 1)
    0xA1, 0x01,         // Collection (Application)
    0x15, 0x00,         // Logical Minimum (data bytes in the report may have minimum value = 0x00)
    0x26, 0xFF, 0x00,   // Logical Maximum (data bytes in the report may have maximum value = 0x00FF = unsigned 255)
  	0x09, 0x20,		      //Vendor Usage
		0x75, 0x08,          //Report Size(8)
		0x95, 0x40,		      //Report Count(64)
    // an "Input", "Output", or "Feature" item)
    0x81, 0x02,         // Input (Data, Array, Abs): Instantiates input packet fields based on the
  	0x09, 0x21,		      //Vendor Usage
		0x95, 0x40,		      //Report Count(64)
    0x91, 0x02,         // Output (Data, Array, Abs): Instantiates output packet fields. Uses same
  	0x09, 0x22,		      //Vendor Usage
		0x95, 0x08,		      //Report Count(8)
		0xb1, 0x02,		      //Feature(Data, Variable, Relative)
    0xC0                // End Collection														
};

/* HID Descriptor */
#define HID_DESCRIPTOR_0        0x09,    /* bLength */                  \
                                0x21,    /* bDescriptorType: HID */     \
                                0x10,    /* bcdHID: 1.10 */             \
                                0x01,                                   \
                                0x21,    /* bCountryCode */             \
                                0x01,    /* bNumDescriptors */          \
                                0x22,    /* bDescriptorType: Report */  \
								sizeof(USB_HID_Mouse_ReportDesc)-1,    /* wDescriptorLength */\
								0x00

/* HID Descriptor */
#define HID_DESCRIPTOR_1        0x09,    /* bLength */                  \
                                0x21,    /* bDescriptorType: HID */     \
                                0x10,    /* bcdHID: 1.10 */             \
                                0x01,                                   \
                                0x21,    /* bCountryCode */             \
                                0x01,    /* bNumDescriptors */          \
                                0x22,    /* bDescriptorType: Report */  \
								sizeof(USB_HID_Keyboard_ReportDesc)-1,    /* wDescriptorLength */\
								0x00
/* HID Descriptor */
#define HID_DESCRIPTOR_2        0x09,    /* bLength */                  \
                                0x21,    /* bDescriptorType: HID */     \
                                0x10,    /* bcdHID: 1.10 */             \
                                0x01,                                   \
                                0x21,    /* bCountryCode */             \
                                0x01,    /* bNumDescriptors */          \
                                0x22,    /* bDescriptorType: Report */  \
								sizeof(USB_HID_custom_ReportDesc)-1,    /* wDescriptorLength */\
								0x00
								/* HID Descriptor */
#define HID_DESCRIPTOR_3        0x09,    /* bLength */                  \
                                0x21,    /* bDescriptorType: HID */     \
                                0x10,    /* bcdHID: 1.10 */             \
                                0x01,                                   \
                                0x21,    /* bCountryCode */             \
                                0x01,    /* bNumDescriptors */          \
                                0x22,    /* bDescriptorType: Report */  \
								sizeof(HIDReportDesc3)-1,    /* wDescriptorLength */\
								0x00

/* 配置描述符 130B：9B 配置头 + 四个接口（接口9B/HID9B/每端点7B）。
 * 接口0=0x81鼠标；接口1=0x82键盘等 IN/0x02 OUT；
 * 接口2=0x83/0x03 raw/VIA；接口3=0x84/0x04桥响应通道。
 * 所有端点声明最大包64B；IN/EP3/EP4 OUT 间隔1ms，EP2 OUT间隔10ms。
 * bmAttributes=0xA0（总线供电并声明远程唤醒），bMaxPower=50*2=100mA；
 * 声明远程唤醒不等于本文件实现了主动唤醒主机。 */
const uint8_t USB_HID_ConfigurationDesc[] =
{
    /* Configuration Descriptor 9*/
    0x09,    /* bLength */             
    0x02,    /* bDescriptorType */     
    0x62+9+9+7+7,    /* wTotalLength 低字节：130B，含全部接口/HID/端点描述符 */
    0x00,                              
    0x04,    /* bNumInterfaces */      
    0x01,    /* bConfigurationValue */ 
    0x00,    /* iConfiguration */      
    0xa0,    /* bmAttributes */        
    0x32,    /* bMaxPower */           
 /****************************************************/   
    /* HID Interface_0 Descriptor 9*/
    0x09,    /* bLength */           
    0x04,    /* bDescriptorType */   
    0x00,    /* bInterfaceNumber */  
    0x00,    /* bAlternateSetting */ 
    0x01,    /* bNumEndpoints */     
    0x03,    /* bInterfaceClass: HID */   
    0x01,    /* bInterfaceSubClass: Boot interface */
    0x02,    /* bInterfaceProtocol: Mouse */
    0x00,    /* iConfiguration */    

//    /* HID Descriptor 9*/
//    0x09,    /* bLength */
//    0x21,    /* bDescriptorType: HID */        
//    0x10,    /* bcdHID: 1.10 */
//    0x01,    
//    0x21,    /* bCountryCode */
//    0x01,    /* bNumDescriptors */
//    0x22,    /* bDescriptorType: Report */
//    sizeof(USB_HID_Mouse_ReportDesc)-1,//0x2E,    /* wDescriptorLength */
//    0x00,
HID_DESCRIPTOR_0,
    /* Endpoint 1 Descriptor 7*/
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x81,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */

/************************************************/
    /* HID Interface_1 Descriptor 9*/
    0x09,    /* bLength */
    0x04,    /* bDescriptorType */
    0x01,    /* bInterfaceNumber */
    0x00,    /* bAlternateSetting */
    0x02,    /* bNumEndpoints */
    0x03,    /* bInterfaceClass: HID */
    0x01,    /* bInterfaceSubClass: Boot interface */
    0x01,    /* bInterfaceProtocol: Keyboard */
    0x00,    /* iConfiguration */

//    /* HID Descriptor 9*/
//    0x09,    /* bLength */
//    0x21,    /* bDescriptorType: HID */        
//    0x10,    /* bcdHID: 1.10 */
//    0x01,    
//    0x21,    /* bCountryCode */
//    0x01,    /* bNumDescriptors */
//    0x22,    /* bDescriptorType: Report */
//    sizeof(USB_HID_Keyboard_ReportDesc)-1,//0x41,    /* wDescriptorLength */
//    0x00,
HID_DESCRIPTOR_1,
    /* Endpoint 2 IN Descriptor 7*/
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x82,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */
    
    /* Endpoint 2 OUT Descriptor 7*/
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x02,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x0A,    /* bInterval */
    #if 1
/***************************************************/
    /* HID Interface_2 Descriptor 9*/
    0x09,    /* bLength */
    0x04,    /* bDescriptorType */
    0x02,    /* bInterfaceNumber */
    0x00,    /* bAlternateSetting */
    0x02,    /* bNumEndpoints */
    0x03,    /* bInterfaceClass: HID */
    0x00,    /* bInterfaceSubClass: */
    0x00,    /* bInterfaceProtocol:  */
    0x00,    /* iConfiguration */

//    /* HID Descriptor 9*/
//    0x09,    /* bLength */
//    0x21,    /* bDescriptorType: HID */        
//    0x10,    /* bcdHID: 1.10 */
//    0x01,    
//    0x21,    /* bCountryCode */
//    0x01,    /* bNumDescriptors */
//    0x22,    /* bDescriptorType: Report */
//    sizeof(USB_HID_custom_ReportDesc)-1,//0x1c,    /* wDescriptorLength */
//    0x00,
	HID_DESCRIPTOR_2,
    /* Endpoint 3 IN Descriptor 7*/
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x83,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */
    
    /* Endpoint 3 OUT Descriptor 7*/
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x03,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */
	
	
    /* HID Interface_3 Descriptor 9*/
    0x09,    /* bLength */
    0x04,    /* bDescriptorType */
    0x03,    /* bInterfaceNumber */
    0x00,    /* bAlternateSetting */
    0x02,    /* bNumEndpoints */
    0x03,    /* bInterfaceClass: HID */
    0x00,    /* bInterfaceSubClass: */
    0x00,    /* bInterfaceProtocol:  */
    0x00,    /* iConfiguration */

//    /* HID Descriptor 9*/
//    0x09,    /* bLength */
//    0x21,    /* bDescriptorType: HID */        
//    0x10,    /* bcdHID: 1.10 */
//    0x01,    
//    0x21,    /* bCountryCode */
//    0x01,    /* bNumDescriptors */
//    0x22,    /* bDescriptorType: Report */
//    sizeof(HIDReportDesc3)-1,//0x1c,    /* wDescriptorLength */
//    0x00,
HID_DESCRIPTOR_3,
    /* EP4 IN：桥响应，7B端点描述符 */
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x84,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */
    
    /* EP4 OUT：仅描述，当前接收回调未消费此端点 */
    0x07,    /* bLength */
    0x05,    /* bDescriptorType */
    0x04,    /* bEndpointAddress */
    0x03,    /* bmAttributes: Interrupt */ 
    0x40,    /* wMaxPacketSize: 64byte */
    0x00,
    0x01,    /* bInterval */	
	
    #endif
};

/* 厂商字符串：长度/类型2B + UTF-16LE 文本12B，索引1。 */
const uint8_t USB_HID_ManufactureDesc[] =
{
    14,        /* bLength */    
    0x03,        /* bDescriptorType */    
    '3', 0x00,   /* BString */
    'T', 0x00,
    'h', 0x00,
    'i', 0x00,
    'h', 0x00,
    'k', 0x00,

};

/* 默认产品字符串：UTF-16LE “Wireless Receiver”，36B，索引2。 */
const uint8_t USB_HID_ProductDesc[] =
{
    36,         /* bLength */
    0x03,         /* bDescriptorType */
    'W', 0x00,    /* BString */
    'i', 0x00,    
    'r', 0x00,    
    'e', 0x00,    
    'l', 0x00,    
    'e', 0x00,    
    's', 0x00,    
    's', 0x00,    
    ' ', 0x00,    
    'R', 0x00,    
    'e', 0x00,    
    'c', 0x00,    
    'e', 0x00,    
    'i', 0x00, 
    'v', 0x00,    
    'e', 0x00, 
    'r', 0x00, 	
};

/* 预留序列号字符串：30B UTF-16LE；设备描述符序列号索引0，未对外引用。 */
const uint8_t USB_HID_SerialNumberDesc[] =
{
    0x1E,         /* bLength */
    0x03,         /* bDescriptorType */
    '2', 0x00,    /* BString */
    '0', 0x00,
    '2', 0x00,
    '2', 0x00,
    '-', 0x00,
    '1', 0x00,
    '2', 0x00,
    '3', 0x00,
    '0', 0x00,
    '-', 0x00,
    'B', 0x00,
    '1', 0x00,
    '3', 0x00,
    '5', 0x00,
};

/* 字符串索引0的语言列表：4B，LANGID=0x0409（美式英语，小端）。 */
const uint8_t USB_HID_LanuageIDDesc[] =
{
    0x04,    /* bLength */
    0x03,    /* bDescriptorType */
    0x09,    /* BString */
    0x04,
};


/* 四份独立9B HID描述符供 GET_DESCRIPTOR(HID) 按接口返回；
 * wDescriptorLength 排除各报表数组自用的第0字节长度前缀。 */
const uint8_t USB_HID_Desc_0[] =
{
    HID_DESCRIPTOR_0,
};

const uint8_t USB_HID_Desc_1[] =
{
    HID_DESCRIPTOR_1,
};
const uint8_t USB_HID_Desc_2[] =
{
    HID_DESCRIPTOR_2,
};

const uint8_t USB_HID_Desc_3[] =
{
    HID_DESCRIPTOR_3,
};
/* ---------------------------- 兼容暂存区操作接口 ---------------------------- */
/*********************************************************************
 * @fn      usb_hid_set_mouse_report
 * @brief   修改旧鼠标暂存区一个字节，不发送。
 * @param   fu8_Index：字节下标0..3（调用方保证）；fu8_Value：该字节原始值。
 * @retval  无。
 */
void usb_hid_set_mouse_report(uint8_t fu8_Index, uint8_t fu8_Value)
{
    HID_Mouse_Report[fu8_Index] = fu8_Value;
    /*
        HID_Report[0]: 0000 0001  left   button
                       0000 0010  right  button
                       0000 0100  middle button
        HID_Report[1]: X (-128 ~ +127)
        HID_Report[2]: Y (-128 ~ +127)
        HID_Report[3]: wheel (-128 ~ +127)
    */
}

/*********************************************************************
 * @fn      usb_hid_set_keyboard_report
 * @brief   向旧8B 6KRO暂存区加入按键；重复键不再加入，6槽满则忽略。
 * @param   fu16_Key：KEY_*修饰键常量或单字节HID usage；不接受任意16位usage。
 * @retval  无，不发送，也不自动转换为当前RID8 NKRO格式。
 */
void usb_hid_set_keyboard_report(uint16_t fu16_Key)
{
    uint32_t i;
    
    switch (fu16_Key)
    {
        case KEY_LEFT_CONTROL:  HID_Keyboard_Report[0] |= 0x01;  break;
        case KEY_LEFT_SHIFT:    HID_Keyboard_Report[0] |= 0x02;  break;
        case KEY_LEFT_ALT:      HID_Keyboard_Report[0] |= 0x04;  break;
        case KEY_LEFT_GUI:      HID_Keyboard_Report[0] |= 0x08;  break;
        case KEY_RIGHT_CONTROL: HID_Keyboard_Report[0] |= 0x10;  break;
        case KEY_RIGHT_SHIFT:   HID_Keyboard_Report[0] |= 0x20;  break;
        case KEY_RIGHT_ALT:     HID_Keyboard_Report[0] |= 0x40;  break;
        case KEY_RIGHT_GUI:     HID_Keyboard_Report[0] |= 0x80;  break;

        default:
        {
            for (i = 2; i < 8; i++)
            {
                if (HID_Keyboard_Report[i] == fu16_Key) 
                {
                    break;
                }
                
                if (HID_Keyboard_Report[i] == 0x00) 
                {
                    HID_Keyboard_Report[i] = fu16_Key;

                    break;
                }
            }
        }break; 
    }
}

/*********************************************************************
 * @fn      usb_hid_clear_keyboard_report
 * @brief   清除旧6KRO暂存区修饰位或普通键，并前移后续普通键。
 * @param   fu16_Key：KEY_*修饰键常量或待释放的单字节usage。
 * @retval  无；键不存在不改状态，不发送报告。
 */
void usb_hid_clear_keyboard_report(uint16_t fu16_Key)
{
    uint32_t i, k;
    
    switch (fu16_Key)
    {
        case KEY_LEFT_CONTROL:  HID_Keyboard_Report[0] &= ~0x01;  break;
        case KEY_LEFT_SHIFT:    HID_Keyboard_Report[0] &= ~0x02;  break;
        case KEY_LEFT_ALT:      HID_Keyboard_Report[0] &= ~0x04;  break;
        case KEY_LEFT_GUI:      HID_Keyboard_Report[0] &= ~0x08;  break;
        case KEY_RIGHT_CONTROL: HID_Keyboard_Report[0] &= ~0x10;  break;
        case KEY_RIGHT_SHIFT:   HID_Keyboard_Report[0] &= ~0x20;  break;
        case KEY_RIGHT_ALT:     HID_Keyboard_Report[0] &= ~0x40;  break;
        case KEY_RIGHT_GUI:     HID_Keyboard_Report[0] &= ~0x80;  break;

        default:
        {
            for (i = 2; i < 8; i++)
            {
                if (HID_Keyboard_Report[i] == fu16_Key) 
                {
                    HID_Keyboard_Report[i] = 0x00;

                    for (k = i; k < 7; k++)
                    {
                        if (HID_Keyboard_Report[k + 1] != 0x00)
                        {
                            HID_Keyboard_Report[k] = HID_Keyboard_Report[k + 1];
                            HID_Keyboard_Report[k + 1] = 0x00;
                        }
                        else 
                        {
                            break;
                        }
                    }

                    break;
                }
            }
        }break; 
    }
}

/* ---------------------------- 兼容发送接口 ---------------------------- */
/*********************************************************************
 * @fn      usb_hid_send_mouse_report
 * @brief   将鼠标暂存区4B尝试写EP1 FIFO；忙时静默跳过，不排队。
 * @param   无；旧接口不保护端点选择，也不检查枚举/挂起状态。
 * @retval  无，不代表主机已收到；桥应用应走try_send及持久队列。
 */
void usb_hid_send_mouse_report(void)
{
    usb_selecet_endpoint(ENDPOINT_1);

    /* FIFO empty */
    if (usb_Endpoints_GET_TxPkrRdy() == false) 
    {
        usb_write_fifo(ENDPOINT_1, HID_Mouse_Report, REPORT0_LENGTH);

        usb_Endpoints_SET_TxPktRdy();
    }
    //memset(HID_Mouse_Report,0,REPORT0_LENGTH);
}

/**
  * @fn      usb_hid_send_mouse_report1
  * @brief   RAM 段旧接口：直接把给定 4B 鼠标报表写 EP1，忙则跳过。
  * @param   report: 报表首地址，至少 4 字节
  * @retval  None
  * @note    不排队、不保护端点选择、不检查 USB 状态，调用者自行保证上下文。
  */
__attribute__((section("ram_code")))void usb_hid_send_mouse_report1(uint8_t *report)
{
    usb_selecet_endpoint(ENDPOINT_1);

    /* FIFO empty */
    if (usb_Endpoints_GET_TxPkrRdy() == false) 
    {
        usb_write_fifo(ENDPOINT_1, report, REPORT0_LENGTH);

        usb_Endpoints_SET_TxPktRdy();
    }
    //memset(HID_Mouse_Report,0,REPORT0_LENGTH);
}
/*********************************************************************
 * @fn      usb_hid_send_keyboard_report
 * @brief   旧兼容接口尝试将8B 6KRO暂存区原样写EP2；不是当前RID8报表编码。
 * @param   无；不检查配置/挂起，不保护端点选择，端点忙则静默跳过。
 * @retval  无，不排队、不转换报表，不保证交付。
 */
void usb_hid_send_keyboard_report(void)
{
    usb_selecet_endpoint(ENDPOINT_2);

    /* FIFO empty */
    if (usb_Endpoints_GET_TxPkrRdy() == false) 
    {
        usb_write_fifo(ENDPOINT_2, HID_Keyboard_Report, REPORT1_LENGTH);

        usb_Endpoints_SET_TxPktRdy();
    }
}
/**
  * @fn      usb_hid_send_keyboard_report1
  * @brief   RAM 段旧接口：把给定报表原样写 EP2，忙则丢弃本次提交。
  * @param   report: 报表首地址，至少 len 字节
  * @retval  None
  * @note    len 由调用方保证与 FIFO/报表长度有效；不保护端点选择、不排队。
  */
__attribute__((section("ram_code")))void usb_hid_send_keyboard_report1(uint8_t *report,uint8_t len)
{
    usb_selecet_endpoint(ENDPOINT_2);

    /* FIFO empty */
    if (usb_Endpoints_GET_TxPkrRdy() == false) 
    {
        usb_write_fifo(ENDPOINT_2, report, len);

        usb_Endpoints_SET_TxPktRdy();
    }
    //memset(HID_Mouse_Report,0,REPORT0_LENGTH);
}

/**
  * @fn      usb_hid_send_custom_report1
  * @brief   RAM 段旧接口：把给定 64B 报表写 EP3，忙则跳过。
  * @param   report: 报表首地址，至少 64 字节
  * @retval  None
  * @note    厂商 OTA 例程使用此接口，不具备桥应用 4 槽异步队列的重试语义。
  */
__attribute__((section("ram_code")))void usb_hid_send_custom_report1(uint8_t *report)
{
    usb_selecet_endpoint(ENDPOINT_3);
	//show_reg(report,REPORT2_LENGTH,1);
    /* FIFO empty */
    if (usb_Endpoints_GET_TxPkrRdy() == false) 
    {
        usb_write_fifo(ENDPOINT_3, report, REPORT2_LENGTH);

        usb_Endpoints_SET_TxPktRdy();
    }
    //memset(HID_Mouse_Report,0,REPORT0_LENGTH);
}

/* ---------------------------- 端点原子收发 ---------------------------- */
/**
  * @fn      usb_hid_tx_busy
  * @brief   查询指定数据端点的发送 FIFO 是否仍占用（TxPktRdy 置位）。
  * @param   endpoint: 数据端点号，非 0x80 方向地址，由调用方保证有效
  * @retval  true 表示端点忙，false 表示可写入
  * @note    关中断保护端点选择，并恢复原端点与 PRIMASK；不判断枚举/挂起状态。
  */
bool usb_hid_tx_busy(uint8_t endpoint)
{
    uint32_t primask = __get_PRIMASK();
    uint8_t saved;
    bool busy;

    __disable_irq();
    saved = usb_get_endpoint();
    usb_selecet_endpoint((enum_Endpoint_t)endpoint);
    busy = usb_Endpoints_GET_TxPkrRdy();
    usb_selecet_endpoint((enum_Endpoint_t)saved);
    __set_PRIMASK(primask);
    return busy;
}

/**
  * @fn      usb_hid_try_send
  * @brief   关中断后原子地检查端点忙状态并写入 FIFO，忙则立即返回失败。
  * @param   endpoint: 端点号，范围 ENDPOINT_1..ENDPOINT_4
  * @param   data: 报表数据首地址，至少 len 字节
  * @param   len: 报表长度，单位字节，范围 1..64
  * @retval  true 表示 FIFO 已接收；false 表示参数非法或端点忙
  * @note    恢复原端点与 PRIMASK；不保存 data 指针、不等待主机、
  *          不检查 USB 配置/挂起，调用方负责持久队列和状态。
  */
bool usb_hid_try_send(uint8_t endpoint, const uint8_t *data, uint8_t len)
{
    uint32_t primask = __get_PRIMASK();
    uint8_t saved;
    bool sent = false;

    if (data == NULL || len == 0u || len > 64u ||
        endpoint < ENDPOINT_1 || endpoint > ENDPOINT_4) {
        return false;
    }
    __disable_irq();
    saved = usb_get_endpoint();
    usb_selecet_endpoint((enum_Endpoint_t)endpoint);
    if (!usb_Endpoints_GET_TxPkrRdy()) {
        usb_write_fifo((enum_Endpoint_t)endpoint, (uint8_t *)data, len);
        usb_Endpoints_SET_TxPktRdy();
        sent = true;
    }
    usb_selecet_endpoint((enum_Endpoint_t)saved);
    __set_PRIMASK(primask);
    return sent;
}

/**
  * @fn      usb_hid_send_QuDongData_report
  * @brief   EP4 旧兼容包装：调用 usb_hid_try_send 并丢弃其结果。
  * @param   report: 报表首地址，至少 len 字节
  * @param   len: 报表长度，单位字节，范围 1..64
  * @retval  None
  * @note    忙时不重试，BOOT 发送方需自行等待端点空闲。
  */
__attribute__((section("ram_code")))void usb_hid_send_QuDongData_report(uint8_t *report,uint8_t len)
{
    (void)usb_hid_try_send(ENDPOINT_4, report, len);
}
/* -------------------------- EP0 控制类请求回调 -------------------------- */
/**
  * @fn      usb_hid_SetReport_Out
  * @brief   EP0 SET_REPORT 数据阶段回调：最多读 8B 并 flush，把 LED 字节存为当前状态。
  * @param   None
  * @retval  None
  * @note    不剥离 RID、不验证接口/报表类型；读完即清数据阶段回调，防止后续 OUT 误复用；
  *          无线转发留给主循环。
  */
static void usb_hid_SetReport_Out(void)
{
    uint8_t buf[8];
    uint8_t count = usb_Endpoint0_get_RxCount();

    if (count > sizeof(buf)) {
        count = (uint8_t)sizeof(buf);
    }
    usb_read_fifo(ENDPOINT_0, buf, count);
    usb_Endpoint0_FlushFIFO();

    Endpoint_0_DataOut_Handler = NULL;

    if (count >= 1u) {
        /* 控制 SET_REPORT 有的主机带 RID 前缀、有的不带，统一提取 LED 字节。 */
        uint8_t led = (count >= 2u && buf[0] == (uint8_t)KB_RID) ? buf[1] : buf[0];
        s_led_state   = led;
        s_led_changed = 1u;
    }
}

/*********************************************************************
 * @fn      usb_hid_ClassRequest_Handler
 *
 * @brief   EP0 HID类请求：保存/读取协议值，SET_REPORT安装LED数据回调，
 *          GET/SET_IDLE回STALL；GET_REPORT及其他请求在此未实现。
 * @param   pStandardRequest：SETUP字段；pReturnData：输出数据指针/字节数。
 * @retval  无；静态HID_Protocol为全接口共用，初始Report=1，非实际编码切换。
 */
static void usb_hid_ClassRequest_Handler(usb_StandardRequest_t* pStandardRequest, usb_ReturnData_t* pReturnData)
{
    static uint8_t HID_Protocol = 1;    // 0: Boot   Protocol
                                        // 1: Report Protocol

    switch (pStandardRequest->bRequest)
    {
        case HID_GET_PROTOCOL:
        {
            pReturnData->DataBuffer = &HID_Protocol;
            pReturnData->DataLength = 1;
        }break;

        case HID_SET_PROTOCOL:
        {
            HID_Protocol = pStandardRequest->wValue[0];
        }break;

        case HID_SET_REPORT:
        {
            /* 数据阶段由 usb_hid_SetReport_Out 读取 */
            Endpoint_0_DataOut_Handler = usb_hid_SetReport_Out;
        }break;

        case HID_GET_IDLE:
        {
            /* Device does not support Getidle command */
            usb_Endpoint0_SendStall();
        }break;

        case HID_SET_IDLE:
        {
            /* Device does not support Setidle command */
            usb_Endpoint0_SendStall();
        }break;

        default: break; 
    }
}

/*********************************************************************
 * @fn      usb_hid_StandardClassRequest_Handler
 *
 * @brief   按wIndex低字节接口0..3返回报表描述符或9B HID描述符。
 * @param   pStandardRequest：SETUP请求；pReturnData：描述符指针及长度（B）。
 * @retval  无；报表数组跳过本地长度前缀；不支持的类型/接口不填返回数据。
 */
static void usb_hid_StandardClassRequest_Handler(usb_StandardRequest_t* pStandardRequest, usb_ReturnData_t* pReturnData)
{
    switch (pStandardRequest->wValue[1])
    {
        case DESCRIPTOR_HID_REPORT:
        {
            if (pStandardRequest->wIndex[0] == 0){
                pReturnData->DataLength =  USB_HID_Mouse_ReportDesc[0];
                pReturnData->DataBuffer = &USB_HID_Mouse_ReportDesc[1];
            }
            else if (pStandardRequest->wIndex[0] == 1){
                pReturnData->DataLength =  USB_HID_Keyboard_ReportDesc[0];
                pReturnData->DataBuffer = &USB_HID_Keyboard_ReportDesc[1];
            }
            else if (pStandardRequest->wIndex[0] == 2){
                pReturnData->DataLength =  USB_HID_custom_ReportDesc[0];
                pReturnData->DataBuffer = &USB_HID_custom_ReportDesc[1];
            }
            else if (pStandardRequest->wIndex[0] == 3){
                pReturnData->DataLength =  HIDReportDesc3[0];
                pReturnData->DataBuffer = &HIDReportDesc3[1];
            }			
        }break;

        case DESCRIPTOR_HID:
        {
            if (pStandardRequest->wIndex[0] == 0){
                pReturnData->DataLength = 9;
                pReturnData->DataBuffer = (uint8_t *)USB_HID_Desc_0;
            }
            else if (pStandardRequest->wIndex[0] == 1){
                pReturnData->DataLength = 9;
                pReturnData->DataBuffer = (uint8_t *)USB_HID_Desc_1;
            }
            else if (pStandardRequest->wIndex[0] == 2){
                pReturnData->DataLength = 9;
                pReturnData->DataBuffer = (uint8_t *)USB_HID_Desc_2;
            }
            else if (pStandardRequest->wIndex[0] == 3){
                pReturnData->DataLength = 9;
                pReturnData->DataBuffer = (uint8_t *)USB_HID_Desc_3;
            }			
        }break;

        default: break; 
    }
}
/* ---------------------------- 数据端点 ISR ---------------------------- */
/*********************************************************************
 * @fn      usb_hid_Endpoints_Handler
 *
 * @brief   USB ISR数据端点回调：EP2 OUT只读出并丢弃，不用于LED；
 *          EP3 OUT读最多64B后送应用分类器或BOOT接收环，EP4 OUT未处理。
 * @param   RxStatus/TxStatus：按端点号置位的中断掩码；本实现忽略TxStatus。
 * @retval  无；栈上包缓冲只在回调有效，接收方必须当场复制，不在此写Flash。
 */
/* 厂商遗留十六进制字符表；接收回调仅显式引用以消除未使用提示，不输出包内容。 */
static char fput_c[]="0123456789abcdef";
void usb_hid_Endpoints_Handler(uint8_t RxStatus, uint8_t TxStatus)
{
    uint8_t lu8_RxCount;
    uint8_t lu8_Buffer[64] = {0,0,0,0};
    (void)fput_c;
    (void)TxStatus;
    if (RxStatus & 1 << ENDPOINT_2) 
    {
        usb_selecet_endpoint(ENDPOINT_2);

        lu8_RxCount = usb_Endpoints_get_RxCount();
        if (lu8_RxCount > sizeof(lu8_Buffer)) {
            lu8_RxCount = sizeof(lu8_Buffer);
        }
        
        usb_read_fifo(ENDPOINT_2, lu8_Buffer, lu8_RxCount);

        /* 主机键盘 LED 输出报表走中断 OUT（RID8 + 1B LED，部分主机省略 RID）。 */
        if (lu8_RxCount >= 2u && lu8_Buffer[0] == (uint8_t)KB_RID) {
            s_led_state = lu8_Buffer[1];
            s_led_changed = 1u;
        } else if (lu8_RxCount >= 1u && lu8_Buffer[0] != (uint8_t)KB_RID) {
            s_led_state = lu8_Buffer[0];
            s_led_changed = 1u;
        }

        usb_Endpoints_FlushRxFIFO();
    }
    if (RxStatus & 1 << ENDPOINT_3){
        usb_selecet_endpoint(ENDPOINT_3);

        lu8_RxCount = usb_Endpoints_get_RxCount();
        if (lu8_RxCount > sizeof(lu8_Buffer)) {
            lu8_RxCount = sizeof(lu8_Buffer);
        }
        
        usb_read_fifo(ENDPOINT_3, lu8_Buffer, lu8_RxCount);
        

        usb_Endpoints_FlushRxFIFO();
#ifdef BRIDGE_FR_BOOT_BUILD
        /* 独立桥BOOT路径：ISR只复制至BOOT字节环；主循环解析v3 COMMAND并执行
         * FW_BEGIN/DATA/END擦写校验，经EP4应答后按BOOT逻辑复位。
         * 这不是usb_hid_ota.c的厂商OS任务OTA协议，二者不可混用。 */
        {
            extern void fr_boot_service_receive(const uint8_t *data, uint16_t len);
            fr_boot_service_receive(lu8_Buffer, lu8_RxCount);
        }
#else
        /* ISR仅分类raw/VIA并入队，主循环才dispatch或发送无线，不能在此写flash。
         * core最大LEN=64、RX ring=300B；64B单包FW_DATA为4B偏移+52B数据。
         * 允许72B帧跨包，包间不能插入padding；仅末包补零，core在帧间忽略。
         * 跨包需及时轮询core，避免5ms半帧超时。 */
        {
            extern void bridge_usb_fr2012a_receive(const uint8_t *data, uint16_t len);
            bridge_usb_fr2012a_receive(lu8_Buffer, lu8_RxCount);
        }
#endif
    }
#ifdef BRIDGE_FR_BOOT_BUILD
    if (RxStatus & (1u << ENDPOINT_4)) {
        extern void fr_boot_service_receive(const uint8_t *data, uint16_t len);
        usb_selecet_endpoint(ENDPOINT_4);
        lu8_RxCount = usb_Endpoints_get_RxCount();
        if (lu8_RxCount > sizeof(lu8_Buffer)) {
            lu8_RxCount = sizeof(lu8_Buffer);
        }
        usb_read_fifo(ENDPOINT_4, lu8_Buffer, lu8_RxCount);
        usb_Endpoints_FlushRxFIFO();
        fr_boot_service_receive(lu8_Buffer, lu8_RxCount);
    }
#endif
	
}

/* ------------------------------ 初始化 ------------------------------ */
/*********************************************************************
 * @fn      usb_hid_init
 *
 * @brief   初次初始化及USB总线复位回调：清配置、注册默认描述符/回调，
 *          配置EP1..4 FIFO并启用EP2/3接收与挂起/恢复中断。
 * @param   无；注册的是描述符指针，不复制，也不在这里启用D+上拉。
 * @retval  无；重置会重新注册默认VID/PID/产品名，不保留外层替换的描述符指针。
 */
void usb_hid_init(void)
{
    /* 总线复位必须清掉旧配置，未重新枚举不能提交发送。 */
    extern uint8_t USB_Configuration;
    USB_Configuration = 0u;

    /* Initialize the relevant pointer  */
    usbdev_get_dev_desc((uint8_t *)USB_HID_DeviceDesc);
    usbdev_get_config_desc((uint8_t *)USB_HID_ConfigurationDesc);
//    usbdev_get_hidreport_desc(0, (uint8_t *)USB_HID_Mouse_ReportDesc);
//    usbdev_get_hidreport_desc(1, (uint8_t *)USB_HID_Keyboard_ReportDesc);
//    usbdev_get_hidreport_desc(2, (uint8_t *)USB_HID_custom_ReportDesc);
//	usbdev_get_hidreport_desc(3, (uint8_t *)HIDReportDesc3);
    usbdev_get_string_Manufacture((uint8_t *)USB_HID_ManufactureDesc);
    usbdev_get_string_Product((uint8_t *)USB_HID_ProductDesc);
    usbdev_get_string_SerialNumber((uint8_t *)USB_HID_SerialNumberDesc);
    usbdev_get_string_LanuageID((uint8_t *)USB_HID_LanuageIDDesc);

    Endpoint_0_StandardClassRequest_Handler = usb_hid_StandardClassRequest_Handler;
    Endpoint_0_ClassRequest_Handler = usb_hid_ClassRequest_Handler;

    Endpoints_Handler = usb_hid_Endpoints_Handler;

    USB_Reset_Handler = usb_hid_init;

    /* 新 SDK 的 usb_device_init() 只开时钟/PHY，不配置数据端点 FIFO，
     * 这里沿用厂商 Dongle 例程的 FIFO 布局：地址参数按8B单元，大小编码3；
     * Tx/RxMaxP的8同样按8B单元配置成64B，不是只允许8B USB包。
     * EP1仅TX；EP2/3/4有TX/RX区域，但这里只为EP2/3开启RX中断。 */
    usb_selecet_endpoint(ENDPOINT_1);
    usb_endpoint_Txfifo_config(0x08, 3);
    usb_TxMaxP_set(8);
    usb_RxMaxP_set(8);

    usb_selecet_endpoint(ENDPOINT_2);
    usb_endpoint_Txfifo_config(0x18, 3);
    usb_endpoint_Rxfifo_config(0x20, 3);
    usb_TxMaxP_set(8);
    usb_RxMaxP_set(8);
    usb_RxInt_Enable(ENDPOINT_2);

    usb_selecet_endpoint(ENDPOINT_3);
    usb_endpoint_Txfifo_config(0x28, 3);
    usb_endpoint_Rxfifo_config(0x30, 3);
    usb_TxMaxP_set(8);
    usb_RxMaxP_set(8);
    usb_RxInt_Enable(ENDPOINT_3);

    usb_selecet_endpoint(ENDPOINT_4);
    usb_endpoint_Txfifo_config(0x38, 3);
    usb_endpoint_Rxfifo_config(0x40, 3);
    usb_TxMaxP_set(8);
    usb_RxMaxP_set(8);
#ifdef BRIDGE_FR_BOOT_BUILD
    usb_RxInt_Enable(ENDPOINT_4);
#endif

    usb_SuspendDetectEn();
    usb_SingleInt_Enable(USB_INT_STATUS_SUSPEND);
    usb_SingleInt_Enable(USB_INT_STATUS_RESUME);
}

