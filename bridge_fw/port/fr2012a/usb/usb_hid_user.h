/**
  ******************************************************************************
  * @file    usb_hid_user.h
  * @author  QMK-Wireless（原始版本 FreqChip Firmware Team）
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   USB HID 用户层头文件：报表长度与报表 ID 定义、兼容暂存区声明，
  *          以及 EP0 控制请求与数据端点收发接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * Copyright (c) 2021 FreqChip. All rights reserved.
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 报表映射：
  *   EP1 鼠标 4B 无 RID；EP2 键盘 RID8 / 系统 RID1 / 消费者 RID2；
  *   EP3 raw/VIA 双向 64B 无 RID；EP4 桥响应 64B 无 RID。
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


/* ---------------------------- 兼容暂存区操作接口 ---------------------------- */
/**
  * @fn      usb_hid_set_mouse_report
  * @brief   修改旧鼠标暂存区的一个字节，不发送。
  * @param   fu8_Index: 字节下标 0..3，由调用方保证
  * @param   fu8_Value: 该字节的原始值
  * @retval  None
  */
void usb_hid_set_mouse_report(uint8_t fu8_Index, uint8_t fu8_Value);

/**
  * @fn      usb_hid_set_keyboard_report
  * @brief   向旧 8B 6KRO 暂存区加入按键，6 个键槽满则忽略。
  * @param   fu16_Key: KEY_* 修饰键常量或单字节 usage
  * @retval  None
  * @note    不发送，也不自动转换成当前 RID8 NKRO 格式。
  */
void usb_hid_set_keyboard_report(uint16_t fu16_Key);

/**
  * @fn      usb_hid_clear_keyboard_report
  * @brief   释放旧 6KRO 暂存区的按键并整理普通键槽。
  * @param   fu16_Key: KEY_* 修饰键常量或单字节 usage
  * @retval  None
  * @note    不提交 USB，键不存在时状态不变。
  */
void usb_hid_clear_keyboard_report(uint16_t fu16_Key);

/* ---------------------------- 兼容发送接口 ---------------------------- */
/**
  * @fn      usb_hid_send_mouse_report
  * @brief   把 4B 鼠标暂存区尝试写入 EP1。
  * @param   None
  * @retval  None
  * @note    端点忙则跳过，不排队、不保护端点选择。
  */
void usb_hid_send_mouse_report(void);

/**
  * @fn      usb_hid_send_keyboard_report
  * @brief   把 8B 6KRO 暂存区原样提交到 EP2。
  * @param   None
  * @retval  None
  * @note    与当前 RID8 NKRO 报表不匹配，端点忙则跳过。
  */
void usb_hid_send_keyboard_report(void);
/**
  * @fn      usb_hid_send_custom_report1
  * @brief   把 64B 报表尝试写入 EP3。
  * @param   report: 报表首地址，至少 64 字节
  * @retval  None
  * @note    端点忙则跳过，不保护端点选择、不保证交付。
  */
void usb_hid_send_custom_report1(uint8_t *report);


/* ------------------------------ 初始化与 LED ------------------------------ */
/**
  * @fn      usb_hid_init
  * @brief   初始/总线复位入口：重新注册默认描述符、回调与 FIFO 布局，并清除配置。
  * @param   None
  * @retval  None
  * @note    不启用 D+；复位时的重新注册会覆盖外层替换的描述符指针。
  */
void usb_hid_init(void);

/**
  * @fn      usb_hid_led_state
  * @brief   读取最近一次 SET_REPORT 的 LED 掩码。
  * @param   None
  * @retval  LED 数据首字节（bit0..4 为五种锁定指示）
  * @note    不清变更标志。
  */
uint8_t usb_hid_led_state(void);
/**
  * @fn      usb_hid_take_led_change
  * @brief   读取并清零 LED 变更标志。
  * @param   None
  * @retval  0 表示无变化，1 表示期间发生过变化
  * @note    读取与清零并非关中断原子交换。
  */
uint8_t usb_hid_take_led_change(void);

/* ---------------------------- 端点原子收发 ---------------------------- */
/**
  * @fn      usb_hid_try_send
  * @brief   临界区内检查端点忙状态并把报表复制进 FIFO。
  * @param   endpoint: 端点号 EP1..EP4（非方向地址）
  * @param   data: 报表首地址，至少 len 字节
  * @param   len: 报表长度，单位字节，范围 1..64
  * @retval  true 表示已复制进 FIFO；false 表示端点忙或参数非法
  * @note    保存/恢复端点选择与 PRIMASK；不判断枚举/挂起、不排队，
  *          不等价于主机收到；data 返回后可复用。
  */
bool usb_hid_try_send(uint8_t endpoint, const uint8_t *data, uint8_t len);
/**
  * @fn      usb_hid_tx_busy
  * @brief   读取指定端点的硬件 TxPktRdy 状态。
  * @param   endpoint: 端点号，由调用方保证有效
  * @retval  true 表示端点发送 FIFO 仍占用
  * @note    保护端点选择，但不判断 USB 枚举/挂起状态。
  */
bool usb_hid_tx_busy(uint8_t endpoint);
/**
  * @fn      usb_hid_send_mouse_report1
  * @brief   旧接口：把给定 4B 鼠标报表尝试写入 EP1。
  * @param   report: 报表首地址，至少 4 字节
  * @retval  None
  * @note    端点忙则跳过，不保护端点选择。
  */
void usb_hid_send_mouse_report1(uint8_t *report);
/**
  * @fn      usb_hid_send_keyboard_report1
  * @brief   旧接口：把给定报表原样写入 EP2，不做 RID 转换。
  * @param   report: 报表首地址，至少 len 字节
  * @param   len: 报表长度，单位字节
  * @retval  None
  * @note    端点忙则跳过。
  */
void usb_hid_send_keyboard_report1(uint8_t *report, uint8_t len);
/**
  * @fn      usb_hid_send_QuDongData_report
  * @brief   旧接口：把给定报表尝试写入 EP4。
  * @param   report: 报表首地址，至少 len 字节
  * @param   len: 报表长度，单位字节，范围 1..64
  * @retval  None
  * @note    忽略 usb_hid_try_send 的失败结果。
  */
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
