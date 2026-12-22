/* 接收器（USB Dongle）板级配置 —— FR2012A
 *
 * 引脚：
 *   PA4 / UART2_RXD、PA5 / UART2_TXD  调试日志（功能号 0x0B）
 *   PB1                               LED_STAT（输出，链路指示）
 *   PB0                               PAIR_KEY（输入上拉，按下=进入配对）
 *   USB 使用芯片专用 USB PHY，不再占用 PA4/PA5
 *   PA0/PA1 保留给芯片自带 BOOT UART 烧录
 */
#ifndef BRIDGE_BOARD_H
#define BRIDGE_BOARD_H

#define BRIDGE_BOARD_NAME            "dongle"
#define BRIDGE_BOARD_IS_DONGLE       1
#define BRIDGE_BOARD_HAS_USB         1
#define BRIDGE_BOARD_HAS_PAIR_KEY    1

/* 镜像头板型 ID：写入 jump_table 的 firmware_version 高 16 位。
 * jump_table 必须固定在镜像偏移 0，reserved_data 由厂商库占用，不能前置独立头。 */
#define BRIDGE_IMAGE_BOARD_ID        0x01u
#define BRIDGE_IMAGE_BOARD_TAG       (0x42000000u | ((uint32_t)BRIDGE_IMAGE_BOARD_ID << 16))

#ifndef BRIDGE_BOARD_LOG_ENABLE
#define BRIDGE_BOARD_LOG_ENABLE      1
#endif
#ifndef BRIDGE_BOARD_LOG_LEVEL
#define BRIDGE_BOARD_LOG_LEVEL       4
#endif

/* Dongle 无 SK32，也没有串口数据面（键盘侧 UART 协议已移除） */

/* ---- 状态指示 / 配对按键 ---- */
#define BRIDGE_PIN_LED_STAT_PORT     'B'
#define BRIDGE_PIN_LED_STAT_NUM      1
#define BRIDGE_PIN_PAIR_KEY_PORT     'B'
#define BRIDGE_PIN_PAIR_KEY_NUM      0

/* ---- 调试串口：UART2 / PA4(RX)、PA5(TX) ---- */
#define BRIDGE_PIN_DBG_RX_PORT       'A'
#define BRIDGE_PIN_DBG_RX_NUM        4
#define BRIDGE_PIN_DBG_TX_PORT       'A'
#define BRIDGE_PIN_DBG_TX_NUM        5
#define BRIDGE_DBG_UART              2

/* ---- USB 设备描述符标识（与目标键盘 via.json 保持一致）---- */
#define BRIDGE_USB_VID               0x3A27u
#define BRIDGE_USB_PID               0xFFC1u

#endif /* BRIDGE_BOARD_H */
