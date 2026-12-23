/**
  ******************************************************************************
  * @file    bridge_chip.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 芯片适配层对上层暴露的唯一入口：上电引导与主循环轮询，
  *          app/、core/、web/ 均通过本头文件隔离芯片差异。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 芯片适配层（port/fr2012a）对上层暴露的**唯一**入口；app/、core/、web/ 均不感知芯片差异：
 *
 *   app/main.c（或本端口自带的 user_main）──bridge_chip.h──► port/fr2012a ──► core/
 *
 * FR2012A（FreqChip FR800x，Cortex-M3）实现要点：
 *   - 厂商 ROM 启动流程要求用户实现 `user_main()`（而非 `main()`），
 *     由 port/fr2012a/bridge_fr2012a_boot.c 提供；
 *   - BLE 协议栈是闭源库 libfr800x_stack.a，需 jump_table 段描述镜像与栈顶；
 *   - 本芯片只有 BLE 射频，`BRIDGE_RADIO_2G4` 在 v1 映射为「与接收器的私有 BLE 链路」。
 */
#ifndef BRIDGE_CHIP_H
#define BRIDGE_CHIP_H

/**
  * @brief  上电引导：系统时钟 → MAC/BLE 协议栈 → 桥服务注册 → core 初始化。
  * @param  None
  * @retval None
  * @note   接收器侧另在此完成 USB HID 复合设备初始化与看门狗启动。
  */
void bridge_chip_boot(void);

/**
  * @brief  每轮主循环：串口 TX 排空 → BLE 连接维护 → USB(Dongle) → core 主循环。
  * @param  None
  * @retval None
  * @note   接收器 APP 由本函数每轮喂 5 秒看门狗。
  */
void bridge_chip_poll(void);

#endif /* BRIDGE_CHIP_H */
