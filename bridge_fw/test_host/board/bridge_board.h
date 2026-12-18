/* 主机验证用板级配置（test_host）—— 仅供 PC 端编译 core/ + port/ch58x 使用
 *
 * 保真约定：本文件镜像 app/dongle/bridge_board.h 的**被引用宏**，取值必须完全一致。
 *           若在此处放宽（例如额外定义已删除的引脚宏），port_gpio_init() 就会走一条
 *           固件上不存在的分支，主机测试即失去意义。
 *
 * 固件只保留接收器（Dongle）角色，故本文件只有 Dongle 分支。
 */
#ifndef BRIDGE_BOARD_H
#define BRIDGE_BOARD_H

#define BRIDGE_BOARD_NAME            "dongle"
#define BRIDGE_BOARD_IS_DONGLE       1

/* ---- 日志（D13） ---- */
#ifndef BRIDGE_BOARD_LOG_ENABLE
#define BRIDGE_BOARD_LOG_ENABLE      1
#endif
#ifndef BRIDGE_BOARD_LOG_LEVEL
#define BRIDGE_BOARD_LOG_LEVEL       4      /* DEBUG */
#endif

/* ---- Dongle 无 SK32 侧串口；此处仅给占位，避免编译期引用为空 ---- */
#define BRIDGE_PIN_UART_RX_PORT      'A'    /* PA8 / RXD1 */
#define BRIDGE_PIN_UART_RX_NUM       8
#define BRIDGE_PIN_UART_TX_PORT      'A'    /* PA9 / TXD1 */
#define BRIDGE_PIN_UART_TX_NUM       9

/* ---- 状态指示 / 配对按键 ---- */
#define BRIDGE_PIN_LED_STAT_PORT     'A'    /* PA4 */
#define BRIDGE_PIN_LED_STAT_NUM      4
#define BRIDGE_PIN_PAIR_KEY_PORT     'A'    /* PA5 */
#define BRIDGE_PIN_PAIR_KEY_NUM      5

/* ---- 调试串口 UART0（仅 TX，日志单向输出） ---- */
#define BRIDGE_PIN_DBG_TX_PORT       'B'    /* PB7  UART0 TXD */
#define BRIDGE_PIN_DBG_TX_NUM        7

/* ---- 量产 ISP 配置引脚（必须 10k 上拉） ---- */
#define BRIDGE_PIN_ISP_CFG_PORT      'B'    /* PB22 */
#define BRIDGE_PIN_ISP_CFG_NUM       22

/* ---- USB1（Dongle 必用）：PB10=UD- / PB11=UD+ ---- */
#define BRIDGE_BOARD_HAS_USB         1
#define BRIDGE_BOARD_HAS_PAIR_KEY    1

/* ---- USB 设备描述符标识（与目标键盘 via.json 一致） ---- */
#define BRIDGE_USB_VID               0x0194u
#define BRIDGE_USB_PID               0x0463u

#endif /* BRIDGE_BOARD_H */
