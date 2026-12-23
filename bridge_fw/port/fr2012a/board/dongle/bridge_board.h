/**
  ******************************************************************************
  * @file    bridge_board.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 接收器（USB Dongle）板级配置：板型标识、镜像头板型 ID、
  *          USB / LED_STAT / PAIR_KEY / 调试串口的引脚分配与 USB 设备标识。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 接收器（USB Dongle）板级配置 —— FR2012A
 *
 * 引脚：
 *   PA4 / USB_DP、PA5 / USB_DM         （功能号 0x05）
 *   PB1                               LED_STAT（输出，链路指示）
 *   PB0                               PAIR_KEY（输入上拉，按下=进入配对）
 *   调试日志：UART0_TXD / PA1（仅 TX，功能号 0x04）
 */
#ifndef BRIDGE_BOARD_H
#define BRIDGE_BOARD_H

/* ------------------------------ 板型标识 ------------------------------ */

#define BRIDGE_BOARD_NAME            "dongle"
#define BRIDGE_BOARD_IS_DONGLE       1
#define BRIDGE_BOARD_HAS_USB         1
#define BRIDGE_BOARD_HAS_PAIR_KEY    1

/* ------------------------------ 镜像头板型 ID ------------------------------ */

/* 镜像头板型 ID：写入 jump_table 的 firmware_version 高 16 位。
 * jump_table 必须固定在镜像偏移 0，reserved_data 由厂商库占用，不能前置独立头。 */
#define BRIDGE_IMAGE_BOARD_ID        0x01u
#define BRIDGE_IMAGE_BOARD_TAG       (0x42000000u | ((uint32_t)BRIDGE_IMAGE_BOARD_ID << 16))

/* ------------------------------ 日志开关与等级 ------------------------------ */

#ifndef BRIDGE_BOARD_LOG_ENABLE
#define BRIDGE_BOARD_LOG_ENABLE      1
#endif
#ifndef BRIDGE_BOARD_LOG_LEVEL
#define BRIDGE_BOARD_LOG_LEVEL       4
#endif

/* Dongle 无 SK32，也没有串口数据面（键盘侧 UART 协议已移除） */

/* ------------------------------ 状态指示 / 配对按键 ------------------------------ */

/* LED_STAT：PB1，推挽输出，用于指示无线链路是否已连接 */
#define BRIDGE_PIN_LED_STAT_PORT     'B'
#define BRIDGE_PIN_LED_STAT_NUM      1
/* PAIR_KEY：PB0，上拉输入，按下进入配对 */
#define BRIDGE_PIN_PAIR_KEY_PORT     'B'
#define BRIDGE_PIN_PAIR_KEY_NUM      0

/* ------------------------------ USB（PA4=USB_DP、PA5=USB_DM） ------------------------------ */

#define BRIDGE_PIN_USB_DP_PORT       'A'
#define BRIDGE_PIN_USB_DP_NUM        4
#define BRIDGE_PIN_USB_DM_PORT       'A'
#define BRIDGE_PIN_USB_DM_NUM        5

/* ------------------------------ 调试串口（仅 TX）：UART0 / PA1 ------------------------------ */

#define BRIDGE_PIN_DBG_TX_PORT       'A'
#define BRIDGE_PIN_DBG_TX_NUM        1
#define BRIDGE_DBG_UART              0

/* ------------------------------ USB 设备描述符标识 ------------------------------ */

/* USB 设备描述符标识（与目标键盘 via.json 保持一致） */
#define BRIDGE_USB_VID               0x3A27u
#define BRIDGE_USB_PID               0xFFC1u

#endif /* BRIDGE_BOARD_H */
