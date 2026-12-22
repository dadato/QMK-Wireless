/*
  ******************************************************************************
  * @file    usb_hid.h
  * @author  FreqChip Firmware Team
  * @version V1.0.0
  * @date    2021
  * @brief   Header file for usb_hid.c file
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 FreqChip.
  * All rights reserved.
  ******************************************************************************
*/
#ifndef __USB_HID_USER_H__
#define __USB_HID_USER_H__

#include "stdint.h"
#include "stdbool.h"
#include "string.h"

#include "usb_core.h"
#include "usb_dev.h"

#define KEY_LEFT_CONTROL    (0x1001)
#define KEY_LEFT_SHIFT      (0x1002)
#define KEY_LEFT_ALT        (0x1004)
#define KEY_LEFT_GUI        (0x1008)
#define KEY_RIGHT_CONTROL   (0x1010)
#define KEY_RIGHT_SHIFT     (0x1020)
#define KEY_RIGHT_ALT       (0x1040)
#define KEY_RIGHT_GUI       (0x1080)

/*------------------------------------------------------------------*/
/*  HID Class-Specific Requests                                     */
/*------------------------------------------------------------------*/
#define HID_GET_REPORT      (0x01)
#define HID_GET_IDLE        (0x02)
#define HID_GET_PROTOCOL    (0x03)
#define HID_SET_REPORT      (0x09)
#define HID_SET_IDLE        (0x0A)
#define HID_SET_PROTOCOL    (0x0B)

/* Exported inline functions --------------------------------------------------------*/


/* 修改旧鼠标暂存区：Index为字节下标0..3，Value为原始字节；返回无，不发送。 */
void usb_hid_set_mouse_report(uint8_t fu8_Index, uint8_t fu8_Value);

/* 加入旧8B 6KRO暂存区：Key为KEY_*修饰常量或单字节usage；满槽忽略，无返回。 */
void usb_hid_set_keyboard_report(uint16_t fu16_Key);

/* 释放旧6KRO暂存区的Key并整理普通键槽；Key同上，无返回，不提交USB。 */
void usb_hid_clear_keyboard_report(uint16_t fu16_Key);

/* 旧接口将4B暂存区尝试写EP1；无参数/返回，忙则跳过，不排队/保护端点选择。 */
void usb_hid_send_mouse_report(void);

/* 旧接口直接提交8B 6KRO，不匹配当前RID8 NKRO；无参数/返回，忙则跳过。 */
void usb_hid_send_keyboard_report(void);
/* report至少64B，尝试写EP3；无返回，忙则跳过，不保护端点选择/保证交付。 */
void usb_hid_send_custom_report1(uint8_t *report);


/* 初始/总线复位入口：重注册默认描述符/回调/FIFO，清配置；无参数/返回。
 * 不启用D+，复位注册会覆盖外层替换的描述符指针。 */
void usb_hid_init(void);

/* 无参数；返回SET_REPORT数据首字节LED掩码（bit0..4为五种锁定指示），不清标志。 */
uint8_t usb_hid_led_state(void);
/* 无参数；读取并清变更标志，返回0/1；并非关中断原子交换。 */
uint8_t usb_hid_take_led_change(void);

/* endpoint为端点号EP1..EP4（非方向地址），data至少len字节，len=1..64B。
 * 临界区内保存/恢复端点选择和PRIMASK；true仅表示复制入FIFO，false为忙/参数错。
 * 不判断枚举/挂起、不排队，不等价于主机收到；data返回后可复用。 */
bool usb_hid_try_send(uint8_t endpoint, const uint8_t *data, uint8_t len);
/* endpoint由调用者保证有效；返回硬件TxPktRdy，保护端点选择，不判断USB状态。 */
bool usb_hid_tx_busy(uint8_t endpoint);
/* report至少4B，旧接口尝试写EP1；无返回，忙则跳过，不保护端点选择。 */
void usb_hid_send_mouse_report1(uint8_t *report);
/* report至少len字节，len单位B；旧接口尝试原样写EP2，不转换RID，忙则跳过。 */
void usb_hid_send_keyboard_report1(uint8_t *report, uint8_t len);
/* report至少len字节，len=1..64B，尝试写EP4；无返回，忽略try_send失败。 */
void usb_hid_send_QuDongData_report(uint8_t *report, uint8_t len);

/* 兼容暂存区/旧接口长度，单位B；REPORT1的8B不是当前EP2 RID8的17B报表。
 * 当前映射：EP1鼠标4B无RID；EP2键盘RID8/系统RID1/消费者RID2；
 * EP3 raw/VIA双向64B无RID；EP4桥响应64B无RID。REPORT3/4为旧常量。 */
#define REPORT0_LENGTH    (4)
#define REPORT1_LENGTH    (8)
#define REPORT2_LENGTH    (0x40)
#define REPORT3_LENGTH    (5)
#define REPORT4_LENGTH    (5)

#define	MOUSE_RID			        7 
#define KB_RID					      8
#define ACPI_RID					    1
#define CONSUMER_RID					2
#define VENDOR_RID		        3

extern uint8_t HID_Mouse_Report[REPORT0_LENGTH];

#endif
