/**
  ******************************************************************************
  * @file    wb_kbd_qmk.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-24
  * @brief   wb_kbd 应用库的 QMK 适配层。
  *          为 wb_kbd 提供 USB 在位检测与输入活动计时的默认强实现，
  *          覆盖 wb_kbd.c 中的弱默认钩子；键盘把 wb_kbd.c 与 wb_kbd_qmk.c
  *          一起加入 SRC 即可，无需自己写 wb_board_* 或检测回调。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 QMK 三模键盘无线应用库（bridge_fw_client）。
  * 仅适用于 QMK/ChibiOS 构建环境。
  *
  ******************************************************************************
  */

#include "quantum.h"
#include "hal.h"
#include "wb_kbd.h"

/**
  * @fn      wb_kbd_board_usb_present
  * @brief   检测 USB 是否在场（配置完成或总线挂起均视为在场）。
  * @param   None
  * @retval  true: USB 在场；false: USB 未在场
  * @note    与现有 SK32 无线键盘的 USB 判定逻辑保持一致。
  */
bool wb_kbd_board_usb_present(void) {
    return USBD1.state == USB_ACTIVE || USBD1.state == USB_SUSPENDED;
}

/**
  * @fn      wb_kbd_board_idle_elapsed_ms
  * @brief   读取自上次输入活动以来的毫秒数。
  * @param   None
  * @retval  距上次矩阵/编码器/指针活动的毫秒数
  * @note    QMK 在输入活动时刷新该计时，直接作为应用库的空闲判定依据。
  */
uint32_t wb_kbd_board_idle_elapsed_ms(void) {
    return last_input_activity_elapsed();
}
