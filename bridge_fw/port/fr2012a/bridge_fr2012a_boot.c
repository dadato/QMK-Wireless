/**
  ******************************************************************************
  * @file    bridge_fr2012a_boot.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 上电引导与角色入口：初始化时钟、MAC、BLE 协议栈与各层服务，
  *          并在 user_main() 主循环中驱动协议栈调度与端口轮询。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 与 CH58x 的差异（见 port/fr2012a/bridge_chip.h 注释）：
 *   1. 厂商 ROM 启动流程调用用户 `user_main()`，因此本文件**不定义 main()**；
 *   2. BLE 闭源库要求两个 jump_table 段：
 *        jump_table_1 = 镜像类型/大小（OTA 与 ROM 自检用）
 *        jump_table_3 = 栈顶地址（ROM 用它设置 MSP）
 *   3. 协议栈调度由 `ble_stack_schedule()` 驱动，放在本文件的主循环里，
 *      保持 bridge_chip_poll() 不含任何厂商头文件。
 *
 * 对应 CH58x：port/ch58x/bridge_ch58x_sdk.c 的 sdk_sys_init/sdk_ble_stack_init
 * + port/ch58x/bridge_ch58x.c 的 bridge_ch58x_init/loop。
 */
#include <string.h>

#include "plf.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "jump_table.h"
#include "ble_stack.h"
#include "gap_api.h"
#include "sys_utils.h"

#include "app_config.h"

#include "bridge_chip.h"
#include "bridge_fr2012a.h"
#include "bridge_fr2012a_sdk.h"
#include "bridge_ble_fr2012a.h"
#include "bridge_gatt_fr2012a.h"
#include "bridge_usb_fr2012a.h"
#include "bridge_app.h"
#include "bridge_log.h"

/* ------------------------------ 模块标识与厂商符号 ------------------------------ */

#define BRIDGE_MOD_BOOT "boot"

/* 厂商库里没有对外声明（只有库内符号），此处自行声明 */
extern void patch_init(void);

/* ------------------------------ ROM 栈与 jump_table 段 ------------------------------ */

#define FR_STACK_SIZE 0x800u

/* ROM 用的栈：由 jump_table_3.stack_top_address 指向其顶端（见 ld/app.ld） */
static uint32_t s_stack[FR_STACK_SIZE / sizeof(uint32_t)]
    __attribute__((section("stack_section"), aligned(8)));

/* jump_table_3：栈顶地址（ROM 据此设置 MSP）与版本字段。
 * firmware_version 高 16 位为板型 ID（BRIDGE_IMAGE_BOARD_TAG，见 board/dongle/bridge_board.h），
 * 低 16 位为本镜像版本号；jump_table 必须固定在镜像偏移 0。 */
const struct jump_table_version_t _jump_table_version
    __attribute__((section("jump_table_3"))) = {
        .stack_top_address = &s_stack[FR_STACK_SIZE / sizeof(uint32_t)],
        .firmware_version  = BRIDGE_IMAGE_BOARD_TAG | 0x0001u,
};

/* jump_table_1：镜像类型与总大小，供 ROM 自检与 OTA 校验使用。 */
const struct jump_table_image_t _jump_table_image
    __attribute__((section("jump_table_1"))) = {
        .image_size = 0x2C000u,
        .image_type = IMAGE_TYPE_APP,
};


/* ------------------------------ BLE 协议栈引导 ------------------------------ */

/**
  * @fn      fr_ble_stack_boot
  * @brief   应用厂商补丁、写入公共 MAC 地址，并按 app_config.h 的参数完成协议栈
  *          资源分配、初始化与绑定管理建立。
  * @param   None
  * @retval  None
  * @note    绑定信息 / 对端服务表分别落在 0x7D000 / 0x7E000（避开本工程 NV 0x7A000）。
  */
static void fr_ble_stack_boot(void)
{
    uint8_t     mac[6];
    mac_addr_t  addr;

    patch_init();
    if ((sdk_mac_get(mac) == 0) &&
        !((mac[0] == 0xFFu) && (mac[1] == 0xFFu) && (mac[2] == 0xFFu) &&
          (mac[3] == 0xFFu) && (mac[4] == 0xFFu) && (mac[5] == 0xFFu))) {
        memcpy(addr.addr, mac, sizeof(addr.addr));
        gap_address_set(&addr, BLE_ADDR_TYPE_PUBLIC);
    }

    (void)ble_stack_configure(BLE_STACK_ENABLE_MESH,
                              BLE_STACK_ENABLE_CONNECTIONS,
                              BLE_STACK_RX_BUFFER_CNT,
                              BLE_STACK_RX_BUFFER_SIZE,
                              BLE_STACK_TX_BUFFER_CNT,
                              BLE_STACK_TX_BUFFER_SIZE,
                              BLE_STACK_ADV_BUFFER_SIZE,
                              BLE_STACK_RETENTION_RAM_SIZE,
                              BLE_STACK_KEY_STORAGE_OFFSET);
    ble_stack_init();

    /* 绑定信息 / 对端服务表分别落在 0x7D000 / 0x7E000（避开本工程 NV 0x7A000） */
    gap_bond_manager_init(BLE_BONDING_INFO_SAVE_ADDR,
                          BLE_REMOTE_SERVICE_SAVE_ADDR, 8, true);
}

/* ------------------------------ 芯片上电引导 ------------------------------ */

/**
  * @fn      bridge_chip_boot
  * @brief   芯片上电引导总入口：依次完成系统/时钟初始化、调试串口、BLE 协议栈、
  *          射频增强、1ms 时基、桥服务注册、core 初始化与接收器 USB 初始化。
  * @param   None
  * @retval  None
  * @note    接收器 APP 在此启用 5 秒看门狗，之后由 bridge_chip_poll() 每轮喂狗。
  */
void bridge_chip_boot(void)
{
    sdk_sys_init();             /* 时钟 / Flash / GPIO */
    sdk_dbg_uart_init(921600u);
    sdk_dbg_uart_write((const uint8_t *)"SYS OK\r\n", 8u);

    fr_ble_stack_boot();        /* MAC + 协议栈 + 绑定管理 */
    sdk_dbg_uart_write((const uint8_t *)"BLE OK\r\n", 8u);
    /* 厂商快速响应（double rate）：必须在 patch_init() 之后调用；
     * 本包库未导出 → 返回 false，连接间隔回落到 7.5ms。 */
    (void)sdk_rf_fast_response_enable();
    sdk_rf_set_tx_power_max();
    sdk_tick_init();            /* 1ms 时基（协议栈 os_timer 就绪后） */

    bridge_fr_ble_init();       /* GAP 回调 / 安全参数 / HID + 桥服务注册 */
    bridge_gatt_init();

    bridge_app_init();          /* core：日志/GPIO/NV/串口/HID/协议/模式 */

#if BRIDGE_BOARD_IS_DONGLE
    bridge_usb_fr2012a_init();  /* 接收器：USB HID 复合设备 */
#endif

    /* 接收器 APP 启用 5 秒看门狗，主循环由 bridge_chip_poll() 喂狗。 */
    sdk_wdt_enable();

    LOG_I(BRIDGE_MOD_BOOT, "fr2012a up (%s)",
          BRIDGE_BOARD_IS_DONGLE ? "dongle" : "keyboard");
}

/* ------------------------------ 角色入口与主循环 ------------------------------ */

/* 厂商 ROM 的 main() 会调用本函数（见 components/toolchain/gcc/boot_vectors.c） */
/**
  * @fn      user_main
  * @brief   厂商 ROM 启动流程调用的用户入口：先执行 bridge_chip_boot()，
  *          随后在主循环中调度 BLE 协议栈并轮询端口层。
  * @param   None
  * @retval  None
  * @note    本函数不返回；协议栈调度条件由 ble_stack_schedule_allow() 决定。
  */
void user_main(void)
{
    bridge_chip_boot();

    for (;;) {
        if (ble_stack_schedule_allow()) {
            ble_stack_schedule();
        }
        bridge_chip_poll();
    }
}
