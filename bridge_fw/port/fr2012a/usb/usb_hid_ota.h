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

