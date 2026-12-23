/**
  ******************************************************************************
  * @file    usb_hid_ota.h
  * @author  QMK-Wireless（原始版本 FreqChip Firmware Team）
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   厂商旧式 USB OTA 例程对外接口声明：OS 任务句柄、事件枚举与
  *          命令处理入口。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 本模块是厂商旧式 USB OTA 例程，不是桥 AA55 BOOT 升级入口；
  * 当前桥的 EP3 接收回调不会向本任务投递事件。
  */
#ifndef _USB_HID_OTA_H
#define _USB_HID_OTA_H

#include <stdint.h>
/* 厂商旧OTA任务事件；与桥AA55 BOOT的FW_BEGIN/DATA/END协议无关。
 * USB_HID_OTA_REC的param为完整OTA命令指针；USB_TASK_TEST仅输出测试字符。 */
enum USB_HID_OTA_event_t {
    USB_HID_OTA_REC,
    USB_TASK_TEST,

};

/* OS任务句柄，调用task_init后供外部投递事件；当前桥USB回调未接入此任务。 */
extern uint16_t usb_hid_ota_task_id;


/* 创建厂商OS事件任务；无参数/返回，不启动桥BOOT或配置USB端点。 */
void usb_hid_ota_task_init(void);

/* 任务上下文同步处理厂商OTA命令：p_data含完整命令结构及写入数据，调用者保证长度。
 * 地址为Flash字节偏移，命令长度单位B；无返回，不释放p_data，可能擦写或复位。
 * 查询基址/擦页/写入/生成B区信息并复位；可选OTA_CRC_CHECK增加整包CRC检查。
 * EP3响应仅尽力提交、忙则跳过；此接口无接收长度校验，不能直接喂任意USB包。 */
void usb_hid_otas_recv_data(uint8_t *p_data);
#endif

