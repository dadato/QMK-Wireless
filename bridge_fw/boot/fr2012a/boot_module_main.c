#include <string.h>
#include "boot_common.h"
#include "pin_map.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_system.h"
#include "driver_flash.h"
#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "co_math.h"

#define FW_CHUNK_MAX 56u /* v3(10)+COMMAND(2)+offset(4)+data(56)=72 <= 74B */

static uint32_t s_boot_stack[FR_BOOT_STACK_SIZE / 4u] __attribute__((section("stack_section")));
const struct jump_table_version_t _jump_table_version __attribute__((section("jump_table_3"))) = {
    &s_boot_stack[FR_BOOT_STACK_SIZE / 4u], FR_BOOT_IMAGE_BOARD_TAG | 0x0001u
};
const struct jump_table_image_t _jump_table_image __attribute__((section("jump_table_1"))) = {
    FR_BOOT_SIZE, IMAGE_TYPE_APP
};

static UART_HandleTypeDef s_boot_uart;

static void boot_uart_init(void)
{
    GPIO_InitTypeDef gpio_cfg;

#if FR_UART_USE_PA01
    __SYSTEM_UART0_CLK_ENABLE();
    __SYSTEM_UART0_CLK_SELECT_96M();
    system_regs->rst.uart0_rst = 0;
#else
    __SYSTEM_UART1_CLK_ENABLE();
    system_regs->rst.uart1_rst = 0;
#endif
    __SYSTEM_GPIO_CLK_ENABLE();
    pmu_set_pin_to_CPU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);

    gpio_cfg.Pin = FR_UART_PIN_MASK;
    gpio_cfg.Mode = GPIO_MODE_AF_PP;
    gpio_cfg.Pull = GPIO_PULLUP;
#if FR_UART_USE_PA01
    gpio_cfg.Alternate = GPIO_FUNCTION_4;
#else
    gpio_cfg.Alternate = GPIO_FUNCTION_5;
#endif
    gpio_init((enum_GPIOx_t)FR_UART_PORT, &gpio_cfg);

    memset(&s_boot_uart, 0, sizeof(s_boot_uart));
#if FR_UART_USE_PA01
    s_boot_uart.UARTx = Uart0;
#else
    s_boot_uart.UARTx = Uart1;
#endif
    s_boot_uart.Init.BaudRate = 921600u;
    s_boot_uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    s_boot_uart.Init.StopBits = UART_STOPBITS_1;
    s_boot_uart.Init.Parity = UART_PARITY_NONE;
    s_boot_uart.Init.FIFO_Mode = UART_FIFO_ENABLE;
    (void)uart_init_ex(&s_boot_uart);
    __UART_RxFIFO_THRESHOLD((&s_boot_uart), 0);
    __UART_INT_RX_ENABLE(s_boot_uart.UARTx);
#if FR_UART_USE_PA01
    NVIC_SetPriority(UART0_IRQn, 2);
    NVIC_EnableIRQ(UART0_IRQn);
#else
    NVIC_SetPriority(UART1_IRQn, 2);
    NVIC_EnableIRQ(UART1_IRQn);
#endif
}

#if FR_UART_USE_PA01
void uart0_isr(void)
#else
void uart1_isr(void)
#endif
{
    struct_UART_t *uart = s_boot_uart.UARTx;
    while ((__UART_GET_STATUS(uart) & STATUS_DR) != 0u) {
        uint8_t byte = (uint8_t)uart->DATA_DLL.DATA;
        fr_boot_service_receive(&byte, 1u);
    }
}

static void boot_tx(void *owner, const uint8_t *raw, uint16_t len)
{
    struct_UART_t *uart = s_boot_uart.UARTx;
    uint16_t i;
    (void)owner;
    for (i = 0u; i < len; ++i) {
        while (!uart->USR.TFNF) {}
        uart->DATA_DLL.DATA = raw[i];
    }
    while (!uart->USR.TFE) {}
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
    /* 与 APP 启动一致：禁止 MCU 自动休眠，避免 UART1 空闲时丢整帧。 */
    system_sleep_disable();
    (void)flash_init(FLASH_RD_TYPE_DUAL, FLASH_WR_TYPE_SINGLE);
    fr_boot_run();

    boot_uart_init();
    fr_boot_service_init(boot_tx, NULL, FR_BOOT_ROLE_ID, FW_CHUNK_MAX);
    __enable_irq();

    for (;;) {
        fr_boot_service_poll();
        if (fr_boot_service_take_reset()) {
            while (!s_boot_uart.UARTx->USR.TFE) {}
            co_delay_100us(50u);
            fr_boot_reset();
        }
    }
}
