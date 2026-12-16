/* 芯片适配层（port/fr2012a）对上层暴露的**唯一**入口。
 *
 * 与 port/ch58x/bridge_chip.h 同名同签名，因此 app/、core/、web/ 均无需改动：
 *
 *   app/main.c（或本端口自带的 user_main）──bridge_chip.h──► port/fr2012a ──► core/
 *
 * FR2012A（FreqChip FR800x，Cortex-M3）与 CH58x 的差异只在 port 层：
 *   - 厂商 ROM 启动流程要求用户实现 `user_main()`（而非 `main()`），
 *     由 port/fr2012a/bridge_fr2012a_boot.c 提供；
 *   - BLE 协议栈是闭源库 libfr800x_stack.a，需 jump_table 段描述镜像与栈顶；
 *   - 本端口业务射频通过 BLE 栈实现，`BRIDGE_RADIO_2G4` 映射为私有 BLE GATT 链路，
 *     不代表已实现原始 2.4GHz PHY；SRRC 连续载波测试独立于业务数据通路。
 */
#ifndef BRIDGE_CHIP_H
#define BRIDGE_CHIP_H

/* 上电引导：系统时钟 → MAC/BLE 协议栈 → 桥服务注册 → core 初始化。 */
void bridge_chip_boot(void);

/* 主循环任务上下文每轮调用：UART TX → BLE 维护 → USB(Dongle) → core → 睡眠。
 * 外层须先推进 SDK BLE 调度；本接口不是中断入口，也不保证排空所有队列。 */
void bridge_chip_poll(void);

#endif /* BRIDGE_CHIP_H */
