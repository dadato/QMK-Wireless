/**
  ******************************************************************************
  * @file    boot_module_main.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 模组端 BOOT 程序入口。
  *          通过 UART（PA0.1 或 UART1）承载 v3 升级协议，与接收器共用 boot_common.c。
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
#include "pin_map.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_system.h"
#include "driver_flash.h"
#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "co_math.h"

/* ------------------------------ 常量定义区 ------------------------------ */

#define FW_CHUNK_MAX 56u /* v3(10)+COMMAND(2)+offset(4)+data(56)=72 <= 74B */

/* ------------------------------ 内部变量区 ------------------------------ */

/* BOOT 专用栈与接收器版本一致，独立放入 stack_section 供链接脚本排布。 */
static uint32_t s_boot_stack[FR_BOOT_STACK_SIZE / 4u] __attribute__((section("stack_section")));
const struct jump_table_version_t _jump_table_version __attribute__((section("jump_table_3"))) = {
    &s_boot_stack[FR_BOOT_STACK_SIZE / 4u], FR_BOOT_IMAGE_BOARD_TAG | 0x0001u
};
const struct jump_table_image_t _jump_table_image __attribute__((section("jump_table_1"))) = {
    FR_BOOT_SIZE, IMAGE_TYPE_APP
};

/* BOOT 期间的协议串口句柄，中断与发送路径都通过它访问 UART 实例。 */
static UART_HandleTypeDef s_boot_uart;

/* ------------------------------ 协议串口初始化 ------------------------------ */

/**
  * @fn      boot_uart_init
  * @brief   初始化 BOOT 协议串口（引脚与波特率由 pin_map.h 决定）。
  * @param   None
  * @retval  None
  * @note    固定 921600 8N1 并开启 RX 中断；接收阈值设为 0 以便逐字节及时入队，
  *          避免空闲期间数据滞留 FIFO 造成丢帧。
  */
static void boot_uart_init(void)
{
    GPIO_InitTypeDef gpio_cfg;

    /* 按板型选择 UART0(PA0.1) 或 UART1，并复位对应控制器。 */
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

    /* 串口引脚配置为复用推挽 + 上拉，复用功能号随所选 UART 变化。 */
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
    /* 中断优先级低于 USB 侧（2 级），但仍高于普通任务，保证不丢帧。 */
#if FR_UART_USE_PA01
    NVIC_SetPriority(UART0_IRQn, 2);
    NVIC_EnableIRQ(UART0_IRQn);
#else
    NVIC_SetPriority(UART1_IRQn, 2);
    NVIC_EnableIRQ(UART1_IRQn);
#endif
}

/* ------------------------------ 协议串口接收中断 ------------------------------ */

/**
  * @fn      uart0_isr / uart1_isr
  * @brief   协议串口接收中断：把 FIFO 中的字节逐个送入 BOOT 协议服务的环形缓冲。
  * @param   None
  * @retval  None
  * @note    中断中只做入队，不解析、不擦写 Flash；解析统一在主循环完成。
  */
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

/* ------------------------------ 协议串口发送 ------------------------------ */

/**
  * @fn      boot_tx
  * @brief   BOOT 协议层的发送回调，把一帧原始数据通过 UART 阻塞发出。
  * @param   owner: 上层传入的上下文指针，UART 通道不关心，直接忽略
  * @param   raw:   待发送的帧数据
  * @param   len:   帧长度
  * @retval  None
  * @note    发送结束前等待发送 FIFO 排空，确保应答帧在后续复位前完整上线。
  */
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

/* ------------------------------ 主入口 ------------------------------ */

/**
  * @fn      user_main
  * @brief   模组 BOOT 主入口：先尝试搬镜像并跳转 APP，失败则停在 BOOT 等 UART 升级。
  * @param   None
  * @retval  None
  * @note    本函数正常情况下不会返回：要么跳转 APP，要么进入升级轮询死循环。
  */
void user_main(void)
{
    /* 时钟、QSPI 与 Flash 控制器初始化，参数与 APP 保持一致。 */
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
    /* 冷启动路径：有已就绪镜像则搬运，校验通过则直接跳转 APP（不返回）。 */
    fr_boot_run();

    /* 走到这里说明没有可用的 APP（或存在升级请求），进入 UART 升级模式。 */
    boot_uart_init();
    fr_boot_service_init(boot_tx, NULL, FR_BOOT_ROLE_ID, FW_CHUNK_MAX);
    __enable_irq();

    /* --------------------- 升级服务主循环 --------------------- */
    for (;;) {
        fr_boot_service_poll();
        if (fr_boot_service_take_reset()) {
            /* 先等待应答帧发完再复位，避免主机收不到最后的 ACK。 */
            while (!s_boot_uart.UARTx->USR.TFE) {}
            co_delay_100us(50u);
            fr_boot_reset();
        }
    }
}
