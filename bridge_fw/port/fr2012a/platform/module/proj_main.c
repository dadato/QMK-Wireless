#include <string.h>

#include "platform_context.h"
#include "app_context.h"
#include "config.h"
#include "uart_context.h"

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
    pmu_calibration_stop();
    pmu_oscap_set(0);
    /* 把协议 UART RX 作为 PMU 唤醒源；TX 一并交给 PMU 域保持电平。 */
    pmu_port_wakeup_func_set((enum system_port_t)FR_UART_PORT,
                             (uint8_t)(1u << FR_UART_RX_BIT));
    pmu_set_pin_to_PMU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
}

__attribute__((section("ram_code"))) void user_entry_after_sleep_imp(void)
{
    system_context_t *ctx = app_get_context();

    pmu_port_wakeup_func_clear((enum system_port_t)FR_UART_PORT,
                               (uint8_t)(1u << FR_UART_RX_BIT));
    pmu_set_pin_to_CPU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
    system_sleep_disable();

    if (ctx != NULL && ctx->hal.uart != NULL && ctx->hal.uart->init != NULL) {
        (void)ctx->hal.uart->init(921600u);
    }
    timer0_hw_init();
    pmu_calibration_start(PMU_CALI_SEL_RCLFOSC, LP_RC_CALIB_CNT);
    NVIC_EnableIRQ(PMU_IRQn);
    if (ctx != NULL && ctx->hal.wdt != NULL) {
        if (ctx->hal.wdt->init != NULL) {
            (void)ctx->hal.wdt->init();
        }
        if (ctx->hal.wdt->enable != NULL) {
            ctx->hal.wdt->enable();
        }
    }
}

void pmu_gpio_isr(uint32_t pin_value)
{
    (void)pin_value;
}

/*
 * 回到运行态：清唤醒源、把 UART 引脚交回 CPU 并按工作波特率重开 UART。
 *
 * 只做「能往外发帧」这一层最小恢复，不再尝试恢复 flash：
 * 深睡唤醒后 SDK 的 flash 命令通道（status/erase/write）是失效的
 * （XIP 读还在，所以代码能继续跑），BLE 协议栈在 ENC 完成时写 bond/key
 * 会永久卡死；即使重新打开 QSPI hclk/ref clk、重跑 flash_init 也救不回来。
 * 因此唤醒后由 app 侧发起整机复位（见 app_main 的 s_wake_reboot_pending），
 * 用干净状态重新回连，避免「唤醒后约 5s 掉链、再二次回连」。
 */
static void deep_sleep_restore_runtime(system_context_t *ctx)
{
    pmu_port_wakeup_func_clear((enum system_port_t)FR_UART_PORT,
                               (uint8_t)(1u << FR_UART_RX_BIT));
    pmu_set_pin_to_CPU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
    system_sleep_disable();

    if (ctx != NULL && ctx->hal.uart != NULL && ctx->hal.uart->init != NULL) {
        (void)ctx->hal.uart->init(921600u);
    }
}

/* 主控下发的深度睡眠入口：真正进入 MCU 深睡，UART RX 唤醒后返回。 */
bool platform_deep_sleep_enter(void)
{
    system_context_t *ctx = app_get_context();
    uart_link_context_t *uart = (ctx != NULL) ? &ctx->uart_link : NULL;
    uint32_t rx_bytes_before = (uart != NULL) ? uart->num_rx_bytes : 0u;
    uint32_t tries;

    if (ctx != NULL && ctx->hal.wdt != NULL && ctx->hal.wdt->disable != NULL) {
        ctx->hal.wdt->disable();
    }
    NVIC_EnableIRQ(PMU_IRQn);
    system_sleep_enable();

    for (tries = 0u; tries < 1000u; ++tries) {
                /*
         * 主控的唤醒脉冲可能比我们真正入睡更早到：
         * 进入深睡要等协议栈把事件排空，偶尔会晚于 ACK 之后 300ms，
         * 而那段时间里 PMU 唤醒源还没生效，
         * 脉冲字节只会被 UART 普通接收，等于白发一次。
         * 所以等待期间只要又收到串口字节，就放弃入睡、按「已唤醒」返回，
         * 由 app_main 照常回 EVENT_WAKEUP —— 单次脉冲也能拿到应答。
         */
        if (uart != NULL && uart->num_rx_bytes != rx_bytes_before) {
            deep_sleep_restore_runtime(ctx);
            return false;
        }
        if (ble_stack_schedule_allow()) {
            ble_stack_schedule();
        }
        GLOBAL_INT_DISABLE();
        if (ble_stack_sleep_check() == 2u) {
            ble_stack_enter_sleep();
            GLOBAL_INT_RESTORE();
            ble_stack_schedule_backward();
            deep_sleep_restore_runtime(ctx);
            return true;
        }
        GLOBAL_INT_RESTORE();
        ble_stack_schedule_backward();
        co_delay_100us(10u);   /* 1ms，等协议栈排空事件后再试 */
    }

    deep_sleep_restore_runtime(ctx);
    return false;
}
