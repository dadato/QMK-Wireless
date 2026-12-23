/**
  ******************************************************************************
  * @file    proj_main.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧模组的 SDK 入口与平台级钩子。
  *          提供 jump_table 元数据、Timer0 毫秒时基、系统引导流程，
  *          以及深睡进／出时的 PMU 唤醒源、引脚归属与 UART/时钟恢复逻辑。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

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

/**
  * @fn      fr_uart_debug_discard
  * @brief   调试串口字节的丢弃钩子，本平台不使用调试串口，直接忽略输入。
  * @param   uart_addr: 串口寄存器基址（未使用）
  * @param   byte: 收到的字节（未使用）
  * @retval  None
  */
void fr_uart_debug_discard(uint32_t uart_addr, uint8_t byte)
{
    (void)uart_addr;
    (void)byte;
}

/* ------------------------------ Jump Table 元数据 ------------------------------ */

/* 由预编译的 BLE 协议栈库提供。 */
extern void patch_init(void);

#define SYSTEM_STACK_SIZE           0x1000u

/* 系统栈：4KB，单独放在 stack_section，起始值由 jump table 指向栈顶。 */
__attribute__((section("stack_section")))
static uint32_t system_stack[SYSTEM_STACK_SIZE / sizeof(uint32_t)];

/*
 * jump table 版本项：告诉 bootloader/工具链本镜像的栈顶与固件版本标签，
 * firmware_version 使用 BRIDGE_IMAGE_BOARD_TAG 以便区分键盘侧与 dongle 侧镜像。
 */
const struct jump_table_version_t _jump_table_version
    __attribute__((section("jump_table_3"))) = {
    .stack_top_address = &system_stack[SYSTEM_STACK_SIZE / sizeof(uint32_t)],
    .firmware_version = BRIDGE_IMAGE_BOARD_TAG,
};

/* jump table 镜像项：声明镜像类型为 APP，并给出镜像占用大小。 */
const struct jump_table_image_t _jump_table_image
    __attribute__((section("jump_table_1"))) = {
    .image_type = IMAGE_TYPE_APP,
    .image_size = APP_IMAGE_SIZE,
};


/* ------------------------------ Timer0 毫秒时基 ------------------------------ */

/* 单调递增的毫秒计数，供应用层使用（ACK 超时、参数计时等）。 */
volatile uint32_t g_tick_ms = 0u;

/**
  * @fn      timer0_isr
  * @brief   Timer0 中断服务程序：清中断标志并累加毫秒计数。
  * @param   None
  * @retval  None
  * @note    必须放在 RAM（ram_code 段）里执行，因为深睡期间 flash 不可用；
  *          函数内只置标志和累加计数，不执行业务逻辑。
  */
__attribute__((section("ram_code"))) void timer0_isr(void)
{
    timer_int_clear(Timer0);
    ++g_tick_ms;
}

/**
  * @fn      timer0_hw_init
  * @brief   初始化 Timer0 为 1ms 周期中断，并设置中断优先级。
  * @param   None
  * @retval  None
  * @note    重载值为 96000-1，对应 96MHz 定时器时钟下的 1ms；
  *          深睡唤醒后必须重新调用一次，否则毫秒时基会停走。
  */
static void timer0_hw_init(void)
{
    __SYSTEM_TIMER_CLK_ENABLE();
    timer_init(Timer0, 96000u - 1u, TIMER_DIV_NONE);
    timer_start(Timer0);
    timer_int_clear(Timer0);
    NVIC_EnableIRQ(TIMER0_IRQn);
    NVIC_SetPriority(TIMER0_IRQn, 4);
}

/* 硬件／SDK 引导层：所有应用逻辑都在 app_init/app_run 里。 */
/**
  * @fn      system_bootstrap
  * @brief   完成上电引导：PMU 子模块、系统时钟、日志、协议栈补丁、
  *          内部 Flash 读通道、BLE 公共地址、协议栈配置与初始化、时基与看门狗。
  * @param   None
  * @retval  None
  * @note    末尾把控制权交给基于 context 的应用层（app_init），
  *          之后才打开全局中断 —— 保证初始化期间不会被中断打断。
  */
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

/**
  * @fn      user_main
  * @brief   SDK 入口：先做系统引导，再进入应用主循环（不返回）。
  * @param   None
  * @retval  0（正常情况下不会执行到这里）
  */
int user_main(void)
{
    system_bootstrap();
    app_run(app_get_context());
    return 0;
}

/* ------------------------------ 深睡前后钩子 ------------------------------ */

/**
  * @fn      user_entry_before_sleep_imp
  * @brief   进入深睡前的钩子：停掉 PMU 校准与振荡电容调节，
  *          配置 PMU 唤醒源，并把协议串口引脚移交给 PMU 域。
  * @param   None
  * @retval  None
  * @note    本函数在 ram_code 段执行，深睡期间 flash 不可访问。
  *          引脚必须交给 PMU 域（pmu_set_pin_to_PMU），深睡中 CPU 域掉电，
  *          引脚留在 CPU 域会失去上下拉，产生漏电或误唤醒。
  */
__attribute__((section("ram_code"))) void user_entry_before_sleep_imp(void)
{
    pmu_calibration_stop();
    pmu_oscap_set(0);
    /* 把协议 UART RX 作为 PMU 唤醒源；TX 一并交给 PMU 域保持电平。 */
    /*
     * FR_UART_PORT/FR_UART_RX_BIT 来自 pin_map.h：
     * 在 UART1 配置下是 PD6（RX）/PD7（TX），在 UART0 配置下是 PA0（RX）/PA1（TX）。
     * 只有 RX 位被登记为唤醒源，主控拉低该脚即可唤醒整机；
     * 这里的引脚掩码是整端口的两脚，保证 TX 在睡眠中不会被拉成浮空。
     */
    pmu_port_wakeup_func_set((enum system_port_t)FR_UART_PORT,
                             (uint8_t)(1u << FR_UART_RX_BIT));
    pmu_set_pin_to_PMU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
}

/**
  * @fn      user_entry_after_sleep_imp
  * @brief   深睡唤醒后的钩子：撤销唤醒源、把串口引脚交回 CPU 域，
  *          恢复 UART、Timer0 时基、PMU 校准与看门狗。
  * @param   None
  * @retval  None
  * @note    同样在 ram_code 段执行；顺序不能乱 —— 必须先 system_sleep_disable()
  *          再重开 UART，否则重开过程中可能再次入睡。
  *          看门狗在唤醒后重新 init + enable，避免深睡期间被复位。
  */
__attribute__((section("ram_code"))) void user_entry_after_sleep_imp(void)
{
    system_context_t *ctx = app_get_context();

    pmu_port_wakeup_func_clear((enum system_port_t)FR_UART_PORT,
                               (uint8_t)(1u << FR_UART_RX_BIT));
    pmu_set_pin_to_CPU((enum system_port_t)FR_UART_PORT, FR_UART_PIN_MASK);
    system_sleep_disable();

    /* UART 恢复：按工作波特率重新初始化协议串口，唤醒帧才发得出去。 */
    if (ctx != NULL && ctx->hal.uart != NULL && ctx->hal.uart->init != NULL) {
        (void)ctx->hal.uart->init(921600u);
    }
    /* 时钟/时基恢复：Timer0 与 PMU 低频振荡器校准需要逐项重开。 */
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

/**
  * @fn      pmu_gpio_isr
  * @brief   PMU 域 GPIO 中断服务程序，本平台不使用 PMU 按键，故为空实现。
  * @param   pin_value: 触发中断的引脚位图（未使用）
  * @retval  None
  */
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
/**
  * @fn      deep_sleep_restore_runtime
  * @brief   从深睡回到运行态的最小恢复：清唤醒源、引脚交回 CPU、
  *          禁止再次入睡并按 921600 重新打开协议 UART。
  * @param   ctx: 系统上下文，可为 NULL（此时跳过 UART 重开）
  * @retval  None
  * @note    只恢复「能往外发帧」这一层，不尝试恢复 flash（原因见上方说明）。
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
/**
  * @fn      platform_deep_sleep_enter
  * @brief   主控下发的深度睡眠入口：关看门狗、开 PMU 中断与睡眠许可，
  *          在 1s 内等协议栈允许睡眠后进入深睡；被串口字节唤醒则直接返回。
  * @param   None
  * @retval  true 表示确实进入过深睡并被唤醒；false 表示未入睡（超时或提前收到字节）
  * @note    最多重试 1000 次、每次间隔 1ms；返回前总会调用
  *          deep_sleep_restore_runtime() 把 UART 恢复可用。
  */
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
