/* CH582F/CH583 接收器（Dongle）—— 应用入口
 *
 * bridge_fw 仅构建接收器（make dongle），板级头取自 app/dongle/bridge_board.h
 * （BRIDGE_BOARD_IS_DONGLE / BRIDGE_BOARD_HAS_USB 由其给出，见 Makefile）。
 * 键盘侧无线模组已停用并改用 FR800x 方案（QMK 客户端 bridge_fw_client）。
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
