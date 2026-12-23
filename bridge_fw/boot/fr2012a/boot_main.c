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

void usb_hid_send_QuDongData_report(uint8_t *report, uint8_t len);

#if defined(__GNUC__) && !defined(__ARMCC_VERSION)
/* SDK app_main installs these BLE-only hooks, but BOOT never starts BLE.
 * GNU --wrap avoids retaining the unused host/profile dependency graph;
 * the SDK startup, modem calibration and Flash hooks remain unchanged. */
void __wrap_rwble_hl_init_imp(void) {}
const void *__wrap_prf_itf_get_imp(uint16_t task_id)
{
    (void)task_id;
    return 0;
}
#endif

#define FW_CHUNK_MAX 48u /* v3(10) + COMMAND cmd/len(2) + offset(4) + data(48) = 64B */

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

static void boot_log(const char *text)
{
    while (*text) {
        while (!Uart0->USR.TFNF) {}
        Uart0->DATA_DLL.DATA = (uint8_t)*text++;
    }
    while (!Uart0->USR.TFE) {}
}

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

/* 接收器 USB 用 PA4/PA5 GPIO 复用，仅关 D+ 上拉不会让主机看到断开。
 * 复位前把两脚切回 GPIO 输出低电平保持 200ms，形成真实 SE0。 */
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

void user_main(void)
{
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
    fr_boot_run();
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
    usb_DP_Pullup_Disable();
    co_delay_100us(2000u);
    boot_log("BOOT: usb_device_init done\r\n");
    usb_hid_init();
    boot_log("BOOT: usb_hid_init done\r\n");
    fr_boot_service_init(boot_tx, NULL, FR_BOOT_ROLE_ID, FW_CHUNK_MAX);
    (void)USB->IntrUSB;
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_SetPriority(USBMCU_IRQn, 1u);
    NVIC_EnableIRQ(USBMCU_IRQn);
    __enable_irq();
    usb_DP_Pullup_Enable();
    boot_log("BOOT: USB ready VID=3A27 PID=FFC0\r\n");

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
