/**
  ******************************************************************************
  * @file    bridge_vendor_compat.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   补齐厂商示例主程序引用、但本工程用不到的两个符号的空实现，
  *          避免链接阶段出现未定义符号。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 厂商示例主程序提供的符号（本工程用不到）——空实现，避免链接缺失。
 *
 *   master_write_data : 厂商 OTA/私有协议的 68B 上行通道（usb_dev.c 的
 *                       HID_GetKbData/HID_GetEEpromData 会调用）；
 *   show_reg          : vendor profile 里的调试打印（hid_service.c 使用）。
 */
#include <stdint.h>

/* 厂商闭源库（sys_utisl.o）已提供 flash_capacity，这里不再定义。 */

/**
  * @fn      master_write_data
  * @brief   厂商 OTA/私有协议的上行数据钩子，本工程不启用该通道，空实现。
  * @param   data: 数据指针
  * @param   len: 数据长度（字节）
  * @retval  None
  */
void master_write_data(uint8_t *data, uint8_t len)
{
    (void)data;
    (void)len;
}

/**
  * @fn      show_reg
  * @brief   厂商 profile 的寄存器调试打印钩子，本工程不启用，空实现。
  * @param   data: 数据指针
  * @param   len: 数据长度（字节）
  * @param   dbg_on: 调试开关
  * @retval  None
  */
void show_reg(uint8_t *data, uint32_t len, uint8_t dbg_on)
{
    (void)data;
    (void)len;
    (void)dbg_on;
}
