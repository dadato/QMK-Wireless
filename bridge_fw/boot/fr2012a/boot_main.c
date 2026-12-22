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
    __SYSTEM_UART2_CLK_ENABLE();
    pmu_set_pin_to_CPU(GPIO_PORT_A, (1u << GPIO_BIT_4) | (1u << GPIO_BIT_5));
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, 0x0Bu);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, 0x0Bu);
    uart.UARTx = Uart2;
    uart.Init.BaudRate = 921600u;
    uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    uart.Init.StopBits = UART_STOPBITS_1;
    uart.Init.Parity = UART_PARITY_NONE;
    uart.Init.FIFO_Mode = UART_FIFO_ENABLE;
    uart_init_ex(&uart);
    __UART_INT_RX_DISABLE(Uart2);
    NVIC_DisableIRQ(UART2_IRQn);
}

static void boot_log(const char *text)
{
    while (*text) {
        while (!Uart2->USR.TFNF) {}
        Uart2->DATA_DLL.DATA = (uint8_t)*text++;
    }
    while (!Uart2->USR.TFE) {}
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

void user_main(void)
{
    pmu_sub_init();
    system_set_clock(5u);
    __SYSTEM_GPIO_CLK_ENABLE();
    uart_start();
    boot_log("\r\nBOOT: user_main PA5 921600\r\nBOOT: flash_init enter\r\n");
    (void)flash_init(FLASH_RD_TYPE_DUAL, FLASH_WR_TYPE_SINGLE);
    boot_log("BOOT: flash_init done\r\nBOOT: boot_check enter\r\n");
    fr_boot_run();
    boot_log("BOOT: stay in boot\r\nBOOT: usb_init enter\r\n");
    __SYSTEM_USB_CLK_ENABLE();
    /* PA4/PA5 已改作 UART2 日志，USB 改用芯片专用 USB PHY。 */
    pmu_usb_pad_ctrl(1);
    usb_device_init();
    usb_DP_Pullup_Disable();
    co_delay_100us(2000u);
    boot_log("BOOT: usb_device_init done\r\n");
    usb_hid_init();
    boot_log("BOOT: usb_hid_init done\r\n");
    fr_boot_service_init(boot_tx, NULL, FR_BOOT_ROLE_ID, FW_CHUNK_MAX);
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_EnableIRQ(USBMCU_IRQn);
    __enable_irq();
    usb_DP_Pullup_Enable();
    boot_log("BOOT: USB ready VID=3A27 PID=FFC0\r\n");

    for (;;) {
        fr_boot_service_poll();
        if (fr_boot_service_take_reset()) {
            /* Keep USB IRQ running while the host consumes END/ABORT ACK. */
            co_delay_100us(1000u);
            /* NVIC_SystemReset 不会复位 USB 上拉，先断开 D+ 让主机重新枚举。 */
            usb_DP_Pullup_Disable();
            USB->FAddr = 0;
            co_delay_100us(2000u);
            fr_boot_reset();
        }
    }
}
