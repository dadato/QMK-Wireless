#include <string.h>

#include "platform_context.h"
#include "app_context.h"
#include "config.h"

#include "ble_stack.h"
#include "gap_api.h"
#include "gatt_api.h"

#include "os_timer.h"
#include "co_printf.h"
#include "co_log.h"
#include "sys_utils.h"

#include "jump_table.h"
#include "plf.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_gpio.h"
#include "driver_timer.h"
#include "driver_uart.h"
#include "app_config.h"

#undef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL        (LOG_LEVEL_INFO)
const char *app_tag = "project";

void fr_uart_debug_discard(uint32_t uart_addr, uint8_t byte)
{
    (void)uart_addr;
    (void)byte;
}

/* Provided by the prebuilt BLE stack library. */
extern void patch_init(void);

#define SYSTEM_STACK_SIZE           0x1000u

__attribute__((section("stack_section")))
static uint32_t system_stack[SYSTEM_STACK_SIZE / sizeof(uint32_t)];

const struct jump_table_version_t _jump_table_version
    __attribute__((section("jump_table_3"))) = {
    .stack_top_address = &system_stack[SYSTEM_STACK_SIZE / sizeof(uint32_t)],
    .firmware_version = BRIDGE_IMAGE_BOARD_TAG,
};

const struct jump_table_image_t _jump_table_image
    __attribute__((section("jump_table_1"))) = {
    .image_type = IMAGE_TYPE_APP,
    .image_size = APP_IMAGE_SIZE,
};


/* Monotonic millisecond tick consumed by the app layer (ACK/param timers). */
volatile uint32_t g_tick_ms = 0u;

/* timer0_isr must live in RAM.  It only raises flags/ticks; no application logic. */
__attribute__((section("ram_code"))) void timer0_isr(void)
{
    timer_int_clear(Timer0);
    ++g_tick_ms;
}

static void timer0_hw_init(void)
{
    __SYSTEM_TIMER_CLK_ENABLE();
    timer_init(Timer0, 96000u - 1u, TIMER_DIV_NONE);
    timer_start(Timer0);
    timer_int_clear(Timer0);
    NVIC_EnableIRQ(TIMER0_IRQn);
    NVIC_SetPriority(TIMER0_IRQn, 4);
}

/* Hardware/SDK bootstrap.  All application logic is in app_init/app_run. */
static void system_bootstrap(void)
{
    mac_addr_t mac_addr;
    uint8_t unique_id[6];

    pmu_sub_init();
    system_set_clock(SYSTEM_CLOCK_SEL);
    log_init();
    co_printf("BOOT: module user_main\r\n");
    patch_init();
    system_regs->mdm_qspi_cfg.qspi_ref_128m_en = 1;
    system_regs->mdm_qspi_cfg.qspi_ref_clk_sel = 1;
    system_enable_internal_flash_q_read(0x01);
    system_set_internal_flash_clock_div(0);
    log_init();
    co_printf("BOOT: module platform ready\r\n");

    /* Public BLE address from chip unique id. */
    system_get_unique_ID(unique_id);
    unique_id[5] |= 0xC0;
    memcpy(mac_addr.addr, unique_id, 6);
    gap_address_set(&mac_addr, BLE_ADDR_TYPE_PUBLIC);

    ble_stack_configure(BLE_STACK_ENABLE_MESH,
                        BLE_STACK_ENABLE_CONNECTIONS,
                        BLE_STACK_RX_BUFFER_CNT,
                        BLE_STACK_RX_BUFFER_SIZE,
                        BLE_STACK_TX_BUFFER_CNT,
                        BLE_STACK_TX_BUFFER_SIZE,
                        BLE_STACK_ADV_BUFFER_SIZE,
                        BLE_STACK_RETENTION_RAM_SIZE,
                        BLE_STACK_KEY_STORAGE_OFFSET);
    ble_stack_init();

    system_sleep_disable();
    timer0_hw_init();

    /* Hand off to the ctx-based application. */
    app_init(app_get_context());
    __enable_irq();
    LOG_INFO(app_tag, "init finished\r\n");
}

/* SDK entry point. */
int user_main(void)
{
    system_bootstrap();
    app_run(app_get_context());
    return 0;
}

/* --------------------------- sleep hooks ----------------------------- */
__attribute__((section("ram_code"))) void user_entry_before_sleep_imp(void)
{
    pmu_set_pin_to_PMU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
}

__attribute__((section("ram_code"))) void user_entry_after_sleep_imp(void)
{
    system_sleep_disable();
    pmu_set_pin_to_CPU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
    app_get_context()->hal.uart->init(921600u);
}

void pmu_gpio_isr(uint32_t pin_value)
{
    (void)pin_value;
}
