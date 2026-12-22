/* 接收器（Dongle）—— 通用应用入口（芯片无关）
 *
 * bridge_fw 仅构建接收器（make dongle）；板级头位于 port/<chip>/board/dongle/，
 * 由 port.mk 通过 -I 指定（BRIDGE_BOARD_IS_DONGLE / BRIDGE_BOARD_HAS_USB）。
 * FR2012A 由 ROM 约定入口，实际入口为 port/fr2012a/bridge_fr2012a_boot.c。
 *
 * 本文件**不引用任何芯片专有符号**：初始化与主循环全部经 port/<chip>/bridge_chip.h
 * 暴露的 bridge_chip_boot()/bridge_chip_poll() 入口（见该头分层说明）。
 *
 * 设计说明：目标侧**不使用 TMOS 任务/事件驱动** bridge 逻辑，由主循环直接调用
 * bridge_app_poll()，TMOS 只用于服务 BLE 协议栈（sdk_tmos_process）。
 */
#include "bridge_chip.h"

int main(void)
{
    /* 1. 系统时钟等基础初始化 + 抓取复位源（供 CMD_HID_DIAG 排障上报）
     * 2. 射频/协议栈基础初始化 + USB(接收器) + core 初始化 */
    bridge_chip_boot();

    /* 3. 主循环：TMOS 服务 → 配对键 → bridge_app_poll()；
     *    尾部按状态择一进睡（接收器恒禁睡），唤醒后继续。 */
    for (;;) {
        bridge_chip_poll();
    }
}
