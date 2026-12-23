/**
  ******************************************************************************
  * @file    boot_main.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 接收器（Dongle）BOOT 程序入口。
  *          BOOT 驻留于 Flash 前 128KiB，负责冷启动校验/搬运 APP 镜像，
  *          并在需要时通过 USB HID 完成 v3 协议 OTA 升级。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的常驻 BOOT 程序。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include <string.h>
#include "boot_common.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_system.h"
#include "driver_flash.h"
#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "co_math.h"
#include "usb_core.h"
#include "usb_dev.h"
#include "usb_hid_user.h"

/* ------------------------------ 外部符号声明 ------------------------------ */

/* APP 侧 USB HID 发送例程：BOOT 直接复用，保证 BOOT/APP 二者的报告格式一致。 */
void usb_hid_send_QuDongData_report(uint8_t *report, uint8_t len);

#if defined(__GNUC__) && !defined(__ARMCC_VERSION)
/* SDK app_main installs these BLE-only hooks, but BOOT never starts BLE.
 * GNU --wrap avoids retaining the unused host/profile dependency graph;
 * the SDK startup, modem calibration and Flash hooks remain unchanged. */
/* ---------------------------- BLE 依赖裁剪（GNU） ---------------------------- */
/* BOOT 阶段不启动 BLE，用空的 --wrap 实现切断 SDK 内 BLE host/profile 的链接依赖，
 * 减小 BOOT 体积；SDK 启动、射频校准与 Flash 相关钩子保持原样。 */

/**
  * @fn      __wrap_rwble_hl_init_imp
  * @brief   BLE 主机层初始化钩子的空实现，避免 BOOT 链接进 BLE 协议栈。
  * @param   None
  * @retval  None
  */
void __wrap_rwble_hl_init_imp(void) {}

/**
  * @fn      __wrap_prf_itf_get_imp
  * @brief   Profile 接口获取钩子的空实现，BOOT 不使用任何 BLE profile。
  * @param   task_id: 请求的 profile 任务号，此处忽略
  * @retval  始终返回 0（表示无对应接口表）
  */
const void *__wrap_prf_itf_get_imp(uint16_t task_id)
{
    (void)task_id;
    return 0;
}
#endif

/* ------------------------------ 常量定义区 ------------------------------ */

#define FW_CHUNK_MAX 48u /* v3(10) + COMMAND cmd/len(2) + offset(4) + data(48) = 64B */

/* ------------------------------ 内部变量区 ------------------------------ */

/* BOOT 专用栈：容量由 layout.h 的 FR_BOOT_STACK_SIZE 决定，单独放入 stack_section，
 * 使链接脚本无需为 BOOT 额外预留主栈空间。 */
static uint32_t s_stack[FR_BOOT_STACK_SIZE / 4u] __attribute__((section("stack_section")));
const struct jump_table_version_t _jump_table_version __attribute__((section("jump_table_3"))) = {
    &s_stack[FR_BOOT_STACK_SIZE / 4u], FR_BOOT_IMAGE_BOARD_TAG | 0x0001u
};
const struct jump_table_image_t _jump_table_image __attribute__((section("jump_table_1"))) = {
    FR_BOOT_SIZE, IMAGE_TYPE_APP
};

#ifndef Uart2
#define Uart2 ((struct_UART_t *)UART2_BASE)
#endif

/* ---------------------------- 板级调试串口（日志） ---------------------------- */

/**
  * @fn      uart_start
  * @brief   初始化 BOOT 阶段的调试串口，用于输出启动阶段的关键日志。
  * @param   None
  * @retval  None
  * @note    本函数只做阻塞发送，接收中断与 UART0 中断均被关闭，
  *          避免调试串口的字节混入 BOOT 协议解析链路。
  */
static void uart_start(void)
{
    UART_HandleTypeDef uart;
    memset(&uart, 0, sizeof(uart));
    /* 接收器日志引脚为 PA1 / UART0_TXD，与 APP 的调试串口一致；
     * PA4/PA5 留给 USB_DP/USB_DM（本板无芯片专用 USB 引脚）。 */
    __SYSTEM_UART0_CLK_ENABLE();
    __SYSTEM_UART0_CLK_SELECT_96M();
    system_regs->rst.uart0_rst = 0;
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_1, 0x04u);
    uart.UARTx = Uart0;
    uart.Init.BaudRate = 921600u;
    uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    uart.Init.StopBits = UART_STOPBITS_1;
    uart.Init.Parity = UART_PARITY_NONE;
    uart.Init.FIFO_Mode = UART_FIFO_ENABLE;
    uart_init_ex(&uart);
    __UART_INT_RX_DISABLE(Uart0);
    NVIC_DisableIRQ(UART0_IRQn);
}

/**
  * @fn      boot_log
  * @brief   以轮询方式向调试串口输出一段以 '\0' 结尾的字符串。
  * @param   text: 待输出的字符串指针，必须非空且以 0 结尾
  * @retval  None
  * @note    发送完成后会等待发送 FIFO 排空，保证日志在后续复位/跳转前完整送出。
  */
static void boot_log(const char *text)
{
    while (*text) {
        while (!Uart0->USR.TFNF) {}
        Uart0->DATA_DLL.DATA = (uint8_t)*text++;
    }
    while (!Uart0->USR.TFE) {}
}

/* ---------------------------- USB HID 上报通道 ---------------------------- */

/**
  * @fn      boot_tx
  * @brief   BOOT 协议层的发送回调，把一帧原始数据通过 USB HID 端点 4 上报给主机。
  * @param   owner: 上层传入的上下文指针，USB 通道不关心，直接忽略
  * @param   raw:   待发送的原始帧数据
  * @param   len:   帧长度，超过 64 字节的帧直接丢弃
  * @retval  None
  * @note    报告缓冲固定补零到 64 字节；发送前检测端点忙标志并在端点忙时原地重试，
  *          期间用关中断保护查询与写入的原子性。
  */
static void boot_tx(void *owner, const uint8_t *raw, uint16_t len)
{
    uint8_t report[64];
    (void)owner;
    if (len > sizeof(report)) {
        return;
    }
    memset(report, 0, sizeof(report));
    memcpy(report, raw, len);
    for (;;) {
        bool busy;
        __disable_irq();
        usb_selecet_endpoint(ENDPOINT_4);
        busy = usb_Endpoints_GET_TxPkrRdy();
        if (!busy) {
            usb_hid_send_QuDongData_report(report, sizeof(report));
        }
        __enable_irq();
        if (!busy) {
            break;
        }
    }
}

/* ---------------------------- USB 强制断开 ---------------------------- */

/* 接收器 USB 用 PA4/PA5 GPIO 复用，仅关 D+ 上拉不会让主机看到断开。
 * 复位前把两脚切回 GPIO 输出低电平保持 200ms，形成真实 SE0。 */
/**
  * @fn      usb_force_disconnect
  * @brief   让主机真正检测到 USB 断开，以便复位后重新枚举设备。
  * @param   None
  * @retval  None
  * @note    PA4/PA5 复用为 GPIO 并输出低电平 200ms 模拟 SE0；只拉低 D+ 上拉
  *          不足以让主机判定断开，因此必须走这段 GPIO 处理。
  */
static void usb_force_disconnect(void)
{
    GPIO_InitTypeDef g;

    usb_DP_Pullup_Disable();
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, PORT_FUNC_GPIO);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, PORT_FUNC_GPIO);
    memset(&g, 0, sizeof(g));
    g.Pin = (uint32_t)((1u << GPIO_BIT_4) | (1u << GPIO_BIT_5));
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    gpio_init(GPIO_A, &g);
    gpio_write_pin(GPIO_A, (uint8_t)g.Pin, GPIO_PIN_CLEAR);
    co_delay_100us(2000u);
}

/* ------------------------------ 主入口 ------------------------------ */

/**
  * @fn      user_main
  * @brief   BOOT 程序主入口：先尝试搬镜像并跳转 APP，失败则停在 BOOT 等 USB 升级。
  * @param   None
  * @retval  None
  * @note    本函数正常情况下不会返回：要么跳转 APP，要么进入升级轮询死循环。
  */
void user_main(void)
{
    /* 时钟、QSPI 与 Flash 控制器初始化：参数与 APP 保持一致，保证读速同一。 */
    pmu_sub_init();
    system_set_clock(5u);
    system_regs->mdm_qspi_cfg.qspi_ref_128m_en = 1;
    system_regs->mdm_qspi_cfg.qspi_ref_clk_sel = 1;
    system_enable_internal_flash_q_read(0x01);
    system_set_internal_flash_clock_div(0);
    __SYSTEM_GPIO_CLK_ENABLE();
    system_sleep_disable();
    uart_start();
    boot_log("\r\nBOOT: user_main PA1 921600\r\nBOOT: flash_init enter\r\n");
    (void)flash_init(FLASH_RD_TYPE_DUAL, FLASH_WR_TYPE_SINGLE);
    boot_log("BOOT: flash_init done\r\nBOOT: boot_check enter\r\n");
    /* 冷启动路径：有已就绪镜像则搬运，校验通过则直接跳转 APP（不返回）。 */
    fr_boot_run();
    /* 走到这里说明没有可用的 APP（或存在升级请求），进入 BOOT 升级模式。 */
    boot_log("BOOT: stay in boot\r\nBOOT: usb_init enter\r\n");
    __SYSTEM_USB_CLK_ENABLE();
    __SYSTEM_GPIO_CLK_ENABLE();
    /* 接收器 USB 接在 PA4/PA5，与 APP bridge_usb_fr2012a_init 保持同一套
     * GPIO 复用 USB PHY 初始化；不能使用芯片专用 USB PHY。 */
    NVIC_DisableIRQ(USBMCU_IRQn);
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_SetPriority(USBMCU_IRQn, 1u);
    pmu_usb_pad_ctrl(false);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, PORTA4_FUNC_USB_DP);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, PORTA5_FUNC_USB_DM);
    usb_device_init();
    *(volatile uint32_t *)0x5000003Cu = 0x000C5F09u;
    /* 先保持上拉关闭，等协议层与中断都就绪后再接通，避免主机过早下发配置请求。 */
    usb_DP_Pullup_Disable();
    co_delay_100us(2000u);
    boot_log("BOOT: usb_device_init done\r\n");
    usb_hid_init();
    boot_log("BOOT: usb_hid_init done\r\n");
    /* 注册帧发送回调、本机角色号与单帧数据上限，随后才允许 USB 中断触发。 */
    fr_boot_service_init(boot_tx, NULL, FR_BOOT_ROLE_ID, FW_CHUNK_MAX);
    (void)USB->IntrUSB;
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_SetPriority(USBMCU_IRQn, 1u);
    NVIC_EnableIRQ(USBMCU_IRQn);
    __enable_irq();
    usb_DP_Pullup_Enable();
    boot_log("BOOT: USB ready VID=3A27 PID=FFC0\r\n");

    /* --------------------- 升级服务主循环 --------------------- */
    for (;;) {
        fr_boot_service_poll();
        if (fr_boot_service_take_reset()) {
            /* Keep USB IRQ running while the host consumes END/ABORT ACK. */
            co_delay_100us(1000u);
            /* 先形成真实 USB 断开，避免主机仍保留 BOOT 设备而不重枚举。 */
            usb_force_disconnect();
            /* 接收器在 PMU 看门狗热复位后 USB 不会重新枚举，这里直接搬运并
             * 跳到 APP（与冷启动 fr_boot_run 的跳转路径一致），失败再复位。 */
            if (fr_boot_copy() == BRIDGE_OK) {
                boot_log("BOOT: jump app\r\n");
                fr_boot_jump_app();
            }
            boot_log("BOOT: reset\r\n");
            fr_boot_reset();
        }
    }
}
