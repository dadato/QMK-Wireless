/**
  ******************************************************************************
  * @file    bridge_fr2012a_sdk.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A（FreqChip FR800x，Cortex-M3）SDK 原语实现：系统时钟、1ms 时基、
  *          看门狗、UART、GPIO、Flash、芯片信息与射频增强接口的统一封装。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 本文件是全工程唯一 #include FreqChip SDK 头的文件（USB/HID 适配文件除外，
 * 它们属于厂商代码的薄封装，见 port.mk 的 SDK_BOUNDARY 说明）。
 * 上层只依赖 bridge_fr2012a_sdk.h。 */
#include <string.h>

#include "plf.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_gpio.h"
#include "driver_uart.h"
#include "driver_uart_ex.h"
#include "driver_flash.h"
#include "driver_wdt.h"
#include "driver_timer.h"
#include "os_timer.h"
#include "sys_utils.h"

#include "bridge_fr2012a_sdk.h"
#include "bridge_log.h"
#include "bridge_board.h"

/* ------------------------------ 内部宏定义 ------------------------------ */

#define BRIDGE_MOD_FRSDK "frsdk"

/* 与 app_config.h 保持一致：5 = 96MHz（BLE 库要求） */
#ifndef FR_SYSTEM_CLOCK_SEL
#define FR_SYSTEM_CLOCK_SEL 5u
#endif

/* NV / MAC 分区（512KB Flash，避开 BLE 栈的 0x7D000/0x7E000/0x7F000） */
#define FR_NV_BASE      0x7A000u
#define FR_MAC_BASE     0x7B000u
#define FR_SECTOR_SIZE  0x1000u

/* ------------------------------ 系统 / 时间 ------------------------------ */

static enum_GPIOx_t gpio_port(char p);

static volatile uint32_t s_ms;
static bool              s_ms_timer_ready;

/* Timer0 1ms 硬件节拍：os_timer 在接收器最小系统上只回调一次，不能作为时基。 */
/**
  * @fn      timer0_isr
  * @brief   Timer0 硬件中断服务程序：清中断标志并累加 1ms 软件计数器。
  * @param   None
  * @retval  None
  * @note    放在 ram_code 段执行，避免 Flash 操作期间取指异常。
  */
__attribute__((section("ram_code"))) void timer0_isr(void)
{
    timer_int_clear(Timer0);
    s_ms++;
}

/**
  * @fn      sdk_sys_init
  * @brief   系统级初始化：PMU 子模块、系统时钟、QSPI 参考时钟与内部 Flash 读加速、
  *          GPIO 时钟使能，并关闭 MCU 休眠。
  * @param   None
  * @retval  None
  * @note    v1 不做 MCU 休眠：桥数据面依赖 UART 常开，睡眠唤醒路径待硬件验证。
  */
void sdk_sys_init(void)
{
    pmu_sub_init();
    system_set_clock(FR_SYSTEM_CLOCK_SEL);

    system_regs->mdm_qspi_cfg.qspi_ref_128m_en = 1;
    system_regs->mdm_qspi_cfg.qspi_ref_clk_sel = 1;
    system_enable_internal_flash_q_read(0x01);
    system_set_internal_flash_clock_div(0);

    __SYSTEM_GPIO_CLK_ENABLE();

    /* v1 不做 MCU 休眠：桥数据面依赖 UART 常开，睡眠唤醒路径待硬件验证 */
    system_sleep_disable();
}

/* 1ms 时基：96MHz / 96000 = 1kHz，Timer0 硬件中断累加 s_ms */
/**
  * @fn      sdk_tick_init
  * @brief   配置 Timer0 为 1ms 周期中断，作为 sdk_millis() 的硬件时基。
  * @param   None
  * @retval  None
  * @note    可重复调用：已初始化时直接返回，不会重复配置定时器。
  */
void sdk_tick_init(void)
{
    if (!s_ms_timer_ready) {
        __SYSTEM_TIMER_CLK_ENABLE();
        timer_init(Timer0, 96000u - 1u, TIMER_DIV_NONE);
        timer_start(Timer0);
        timer_int_clear(Timer0);
        NVIC_ClearPendingIRQ(TIMER0_IRQn);
        NVIC_SetPriority(TIMER0_IRQn, 4);
        NVIC_EnableIRQ(TIMER0_IRQn);
        s_ms_timer_ready = true;
    }
}

/**
  * @fn      sdk_millis
  * @brief   获取上电以来的毫秒计数（由 Timer0 中断累加）。
  * @param   None
  * @retval  毫秒计数
  */
uint32_t sdk_millis(void)
{
    return s_ms;
}

/**
  * @fn      sdk_delay_ms
  * @brief   忙等延时指定毫秒数（基于 SDK 的 100us 延时原语）。
  * @param   ms: 延时毫秒数
  * @retval  None
  * @note    os_timer 由 BLE 栈调度推进；纯延时用 SDK 的忙等，避免依赖调度。
  */
void sdk_delay_ms(uint32_t ms)
{
    /* os_timer 由 BLE 栈调度推进；纯延时用 SDK 的忙等，避免依赖调度 */
    co_delay_100us(ms * 10u);
}

/* ------------------------------ 看门狗（接收器 APP） ------------------------------
 * 32 kHz × 5 秒独立看门狗，关闭中断，到期直接复位整机；主循环每轮喂狗。
 * 必须调用 wdt_init() 而不能只 wdt_Enable()：只有 wdt_init() 会设置计数/超时
 * 并清除 PMU_REG_RST_CTRL 中的 PMU_WTD_RST_DIS，否则看门狗无法真正复位芯片。 */
#define SDK_WDT_COUNT    (32000u * 5u)
#define SDK_WDT_TIMEOUT  0xFFu

static bool s_sdk_wdt_started;

/**
  * @fn      sdk_wdt_enable
  * @brief   启动 5 秒独立看门狗（首次调用完成初始化，之后仅重新使能）。
  * @param   None
  * @retval  None
  * @note    初始化时必须走 wdt_init()，否则无法清除 PMU_WTD_RST_DIS 导致看门狗不复位芯片。
  */
void sdk_wdt_enable(void)
{
    if (!s_sdk_wdt_started) {
        wdt_Init_t cfg;

        cfg.WdtCount   = SDK_WDT_COUNT;
        cfg.Timeout    = SDK_WDT_TIMEOUT;
        cfg.IRQ_Enable = WDT_IRQ_DISABLE;
        wdt_init(cfg);
        s_sdk_wdt_started = true;
    } else {
        wdt_Enable();
    }
}

/**
  * @fn      sdk_wdt_feed
  * @brief   喂狗（刷新看门狗计数），仅在看门狗已启动时有效。
  * @param   None
  * @retval  None
  */
void sdk_wdt_feed(void)
{
    if (s_sdk_wdt_started) {
        wdt_Refresh();
    }
}

/* ------------------------------ UART0（桥数据面） ------------------------------
 * 板级引脚见 board/$(TARGET)/bridge_board.h：PA0=UART0_RXD、PA1=UART0_TXD。
 * 注：PA0/PA1 同时是 ROM 串口烧录口（FREQCHIP_Download TX→PA0、RX→PA1）。
 */
#define FR_MUX_UART0     0x04u
#define FR_MUX_UART2     0x0Bu

/* 基版 driver_uart_ex.h 只导出 Uart0/Uart1，UART2 句柄来自 driver_enhance，
 * 这里按 plf.h 的 UART2_BASE 补一个，避免引入两套同名的 driver_system.h。 */
#ifndef Uart2
#define Uart2 ((struct_UART_t *)UART2_BASE)
#endif

static UART_HandleTypeDef s_data_uart;
static bool               s_data_uart_ready;

/**
  * @fn      sdk_data_uart_mux
  * @brief   把 UART0 的 RX/TX 功能号映射到板级指定的端口与引脚，并给 RX 加上拉。
  * @param   rx_port: RX 所在端口字母（'A'~'E'）
  * @param   rx_pin: RX 引脚号
  * @param   tx_port: TX 所在端口字母（'A'~'E'）
  * @param   tx_pin: TX 引脚号
  * @retval  None
  */
void sdk_data_uart_mux(char rx_port, uint8_t rx_pin, char tx_port, uint8_t tx_pin)
{
    uint8_t rp = (uint8_t)(rx_port - 'A');
    uint8_t tp = (uint8_t)(tx_port - 'A');

    system_set_port_mux(rp, rx_pin, FR_MUX_UART0);
    system_set_port_mux(tp, tx_pin, FR_MUX_UART0);
    gpio_set_portpull(gpio_port(rx_port), (uint8_t)(1u << rx_pin), GPIO_PULLUP);
}

/**
  * @fn      sdk_data_uart_init
  * @brief   初始化 UART0 桥数据面：8N1、FIFO 使能、96MHz 时钟源，并打开接收与
  *          线路状态中断。
  * @param   baud: 波特率
  * @retval  None
  */
void sdk_data_uart_init(uint32_t baud)
{
    memset(&s_data_uart, 0, sizeof(s_data_uart));
    s_data_uart.UARTx              = Uart0;
    s_data_uart.Init.BaudRate      = baud;
    s_data_uart.Init.DataLength    = UART_DATA_LENGTH_8BIT;
    s_data_uart.Init.StopBits      = UART_STOPBITS_1;
    s_data_uart.Init.Parity        = UART_PARITY_NONE;
    s_data_uart.Init.FIFO_Mode     = UART_FIFO_ENABLE;

    __SYSTEM_UART0_CLK_ENABLE();
    __SYSTEM_UART0_CLK_SELECT_96M();
    system_regs->rst.uart0_rst = 0;
    uart_init_ex(&s_data_uart);

    __UART_INT_RX_ENABLE(Uart0);
    __UART_INT_LINE_STATUS_ENABLE(Uart0);
    NVIC_ClearPendingIRQ(UART0_IRQn);
    NVIC_SetPriority(UART0_IRQn, 1u);
    NVIC_EnableIRQ(UART0_IRQn);
    s_data_uart_ready = true;
}

/**
  * @fn      sdk_data_uart_write_byte
  * @brief   向 UART0 写入一个字节，写入前等待发送 FIFO 非满。
  * @param   b: 待发送字节
  * @retval  true 表示发送成功，false 表示未就绪或等待超时
  */
bool sdk_data_uart_write_byte(uint8_t b)
{
    uint32_t guard = 200000u;

    if (!s_data_uart_ready) {
        return false;
    }
    while (!Uart0->USR.TFNF) {
        if (--guard == 0u) {
            return false;
        }
    }
    Uart0->DATA_DLL.DATA = b;
    return true;
}

/**
  * @fn      sdk_data_uart_tx_empty
  * @brief   查询 UART0 发送 FIFO 是否已排空。
  * @param   None
  * @retval  true 表示发送 FIFO 为空（数据已全部移出）
  */
bool sdk_data_uart_tx_empty(void)
{
    return s_data_uart_ready && (Uart0->USR.TFE == 1u);
}

/**
  * @fn      sdk_data_uart_irq_enable
  * @brief   开关 UART0 的接收中断及其 NVIC 通道。
  * @param   en: true 表示使能，false 表示关闭
  * @retval  None
  */
void sdk_data_uart_irq_enable(bool en)
{
    if (!s_data_uart_ready) {
        return;
    }
    if (en) {
        __UART_INT_RX_ENABLE(Uart0);
        NVIC_EnableIRQ(UART0_IRQn);
    } else {
        __UART_INT_RX_DISABLE(Uart0);
        NVIC_DisableIRQ(UART0_IRQn);
    }
}

/* UART0 中断向量说明：键盘侧 UART 数据面（AA55 协议）已随键盘目标移除，
 * uart0_isr 不再提供；接收器与主机走 USB（port/fr2012a/usb/）。 */

/* ------------------------------ 调试串口 ------------------------------
 * 模组与接收器统一使用 UART2：PA4 = UART2_RXD、PA5 = UART2_TXD（复用号 0x0B）。
 * PA0/PA1 保留给芯片自带 BOOT UART 烧录。
 */
static UART_HandleTypeDef s_dbg_uart;
static bool               s_dbg_uart_ready;

/**
  * @fn      sdk_dbg_uart_init
  * @brief   初始化调试串口：按 BRIDGE_DBG_UART 选择 UART2（模组/接收器）或 UART0（仅 TX），
  *          配置为 8N1 并使能 FIFO。
  * @param   baud: 波特率
  * @retval  None
  * @note    可重复调用：已初始化时直接返回。
  */
void sdk_dbg_uart_init(uint32_t baud)
{
    if (s_dbg_uart_ready) {
        return;
    }

    memset(&s_dbg_uart, 0, sizeof(s_dbg_uart));
#if BRIDGE_DBG_UART == 2
    pmu_set_pin_to_CPU((enum system_port_t)(BRIDGE_PIN_DBG_RX_PORT - 'A'), 1u << BRIDGE_PIN_DBG_RX_NUM);
    pmu_set_pin_to_CPU((enum system_port_t)(BRIDGE_PIN_DBG_TX_PORT - 'A'), 1u << BRIDGE_PIN_DBG_TX_NUM);
    system_set_port_mux(BRIDGE_PIN_DBG_RX_PORT - 'A', BRIDGE_PIN_DBG_RX_NUM,
                        FR_MUX_UART2);
    system_set_port_mux(BRIDGE_PIN_DBG_TX_PORT - 'A', BRIDGE_PIN_DBG_TX_NUM,
                        FR_MUX_UART2);
    s_dbg_uart.UARTx = Uart2;
    __SYSTEM_UART2_CLK_ENABLE();
#else
    system_set_port_mux(BRIDGE_PIN_DBG_TX_PORT - 'A', BRIDGE_PIN_DBG_TX_NUM,
                        FR_MUX_UART0);
    s_dbg_uart.UARTx = Uart0;
    __SYSTEM_UART0_CLK_ENABLE();
    __SYSTEM_UART0_CLK_SELECT_96M();
    system_regs->rst.uart0_rst = 0;
#endif
    s_dbg_uart.Init.BaudRate   = baud;
    s_dbg_uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    s_dbg_uart.Init.StopBits   = UART_STOPBITS_1;
    s_dbg_uart.Init.Parity     = UART_PARITY_NONE;
    s_dbg_uart.Init.FIFO_Mode  = UART_FIFO_ENABLE;

    uart_init_ex(&s_dbg_uart);
    s_dbg_uart_ready = true;
}

/**
  * @fn      sdk_dbg_uart_write
  * @brief   通过调试串口输出一段数据（阻塞发送）。
  * @param   d: 数据指针
  * @param   len: 数据长度（字节）
  * @retval  None
  * @note    串口未初始化或参数非法时直接返回，不影响主流程。
  */
void sdk_dbg_uart_write(const uint8_t *d, uint16_t len)
{
    if (!s_dbg_uart_ready || d == 0 || len == 0u) {
        return;
    }
    uart_transmit(&s_dbg_uart, (uint8_t *)d, len);
}

/* ------------------------------ GPIO ------------------------------ */

/**
  * @fn      gpio_port
  * @brief   把端口字母转换为 SDK 的 GPIO 端口枚举。
  * @param   p: 端口字母（'A'~'E'），非法值按 GPIO_A 处理
  * @retval  对应的 enum_GPIOx_t 端口枚举
  */
static enum_GPIOx_t gpio_port(char p)
{
    switch (p) {
        case 'B': return GPIO_B;
        case 'C': return GPIO_C;
        case 'D': return GPIO_D;
        case 'E': return GPIO_E;
        default:  return GPIO_A;
    }
}

/**
  * @fn      sdk_gpio_mux_gpio
  * @brief   把指定引脚复用为普通 GPIO 功能。
  * @param   port: 端口字母（'A'~'E'）
  * @param   pin: 引脚号
  * @retval  None
  */
void sdk_gpio_mux_gpio(char port, uint8_t pin)
{
    (void)pin;
    system_set_port_mux((uint8_t)(port - 'A'), pin, PORT_FUNC_GPIO);
}

/**
  * @fn      sdk_gpio_out_init
  * @brief   把指定引脚配置为推挽输出，并设置初始电平。
  * @param   port: 端口字母（'A'~'E'）
  * @param   pin: 引脚号
  * @param   high: true 表示初始输出高电平，false 表示低电平
  * @retval  None
  */
void sdk_gpio_out_init(char port, uint8_t pin, bool high)
{
    GPIO_InitTypeDef g;

    sdk_gpio_mux_gpio(port, pin);
    memset(&g, 0, sizeof(g));
    g.Pin  = (uint32_t)(1u << pin);
    g.Mode = GPIO_MODE_OUTPUT_PP;
    g.Pull = GPIO_NOPULL;
    gpio_init(gpio_port(port), &g);
    gpio_write_pin(gpio_port(port), (uint8_t)(1u << pin),
                   high ? GPIO_PIN_SET : GPIO_PIN_CLEAR);
}

/**
  * @fn      sdk_gpio_in_pullup
  * @brief   把指定引脚配置为上拉输入（按键检测用）。
  * @param   port: 端口字母（'A'~'E'）
  * @param   pin: 引脚号
  * @retval  None
  */
void sdk_gpio_in_pullup(char port, uint8_t pin)
{
    GPIO_InitTypeDef g;

    sdk_gpio_mux_gpio(port, pin);
    memset(&g, 0, sizeof(g));
    g.Pin  = (uint32_t)(1u << pin);
    g.Mode = GPIO_MODE_INPUT;
    g.Pull = GPIO_PULLUP;
    gpio_init(gpio_port(port), &g);
}

/**
  * @fn      sdk_gpio_write
  * @brief   设置指定 GPIO 引脚的输出电平。
  * @param   port: 端口字母（'A'~'E'）
  * @param   pin: 引脚号
  * @param   high: true 表示高电平，false 表示低电平
  * @retval  None
  */
void sdk_gpio_write(char port, uint8_t pin, bool high)
{
    gpio_write_pin(gpio_port(port), (uint8_t)(1u << pin),
                   high ? GPIO_PIN_SET : GPIO_PIN_CLEAR);
}

/**
  * @fn      sdk_gpio_read
  * @brief   读取指定 GPIO 引脚的输入电平。
  * @param   port: 端口字母（'A'~'E'）
  * @param   pin: 引脚号
  * @retval  true 表示当前为高电平
  */
bool sdk_gpio_read(char port, uint8_t pin)
{
    return gpio_read_pin(gpio_port(port), (uint8_t)(1u << pin)) == GPIO_PIN_SET;
}

/* ------------------------------ Flash ------------------------------ */

/**
  * @fn      sdk_flash_read
  * @brief   从内部 Flash 读取一段数据。
  * @param   addr: 起始地址
  * @param   buf: 接收缓冲
  * @param   len: 读取长度（字节）
  * @retval  0 表示成功，-1 表示参数非法或读取失败
  */
int sdk_flash_read(uint32_t addr, void *buf, uint16_t len)
{
    if (buf == 0 || len == 0u) {
        return -1;
    }
    return (flash_read(addr, len, (uint8_t *)buf) == 0u) ? 0 : -1;
}

/**
  * @fn      sdk_flash_write
  * @brief   向内部 Flash 写入一段数据（目标区域须已擦除）。
  * @param   addr: 起始地址
  * @param   buf: 数据源
  * @param   len: 写入长度（字节）
  * @retval  0 表示成功，-1 表示参数非法或写入失败
  */
int sdk_flash_write(uint32_t addr, const void *buf, uint16_t len)
{
    if (buf == 0 || len == 0u) {
        return -1;
    }
    return (flash_write(addr, len, (uint8_t *)buf) != 0u) ? 0 : -1;
}

/**
  * @fn      sdk_flash_erase
  * @brief   擦除内部 Flash 的一段区域（按扇区对齐）。
  * @param   addr: 起始地址
  * @param   len: 擦除长度（字节）
  * @retval  0 表示成功，-1 表示擦除失败
  */
int sdk_flash_erase(uint32_t addr, uint32_t len)
{
    return (flash_erase(addr, len) != 0u) ? 0 : -1;
}

/**
  * @fn      sdk_flash_id
  * @brief   读取内部 Flash 的芯片 ID。
  * @param   None
  * @retval  Flash ID（用于生成无唯一 MAC 时的地址后缀）
  */
uint32_t sdk_flash_id(void)
{
    return flash_read_id();
}

/* ------------------------------ 芯片信息 / 系统 ------------------------------ */

/**
  * @fn      sdk_mac_get
  * @brief   获取本机 6 字节 MAC：优先读 0x7B000 扇区，全 0xFF 时用 Flash ID 生成并固化。
  * @param   mac: 输出缓冲，至少 6 字节
  * @retval  0 表示成功，-1 表示参数非法或读取失败
  * @note    无芯片唯一 MAC 时生成 02:00:ID0:ID1:ID2:5A 并写入专用扇区，此后保持不变。
  */
int sdk_mac_get(uint8_t mac[6])
{
    static const uint8_t erased[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    uint8_t buf[8];

    if (mac == 0) {
        return -1;
    }
    if (sdk_flash_read(FR_MAC_BASE, buf, sizeof(buf)) != 0) {
        return -1;
    }
    if (memcmp(buf, erased, 6) == 0) {
        uint32_t id = sdk_flash_id();
        uint8_t  i;

        /* 无芯片唯一 MAC：用 Flash ID + 固定前缀生成，写入专用扇区后固定 */
        buf[0] = 0x02; buf[1] = 0x00;
        buf[2] = (uint8_t)(id);
        buf[3] = (uint8_t)(id >> 8);
        buf[4] = (uint8_t)(id >> 16);
        buf[5] = 0x5A;
        (void)sdk_flash_erase(FR_MAC_BASE, FR_SECTOR_SIZE);
        (void)sdk_flash_write(FR_MAC_BASE, buf, 6u);
        for (i = 0u; i < 6u; i++) {
            mac[i] = buf[i];
        }
        return 0;
    }
    memcpy(mac, buf, 6u);
    return 0;
}

/**
  * @fn      sdk_reset
  * @brief   短延时后执行系统复位。
  * @param   None
  * @retval  None
  * @note    复位前留出 20ms 让调试串口把最后一段日志送出。
  */
void sdk_reset(void)
{
    co_delay_100us(200);
    NVIC_SystemReset();
}

/**
  * @fn      sdk_enter_bootloader
  * @brief   请求进入升级模式（当前实现等价于系统复位）。
  * @param   None
  * @retval  None
  * @note    FR2012A 的 ROM ISP 入口由厂商烧录工具/Boot 引脚决定，当前无软件入口；
  *          后续按 EVB 手册补充。
  */
void sdk_enter_bootloader(void)
{
    /* FR2012A 的 ROM ISP 入口由厂商烧录工具/Boot 引脚决定，当前无软件入口；
     * 与 sdk_reset 等价，后续按 EVB 手册补充。 */
    sdk_reset();
}

/**
  * @fn      sdk_sleep_disable
  * @brief   关闭 MCU 休眠，保持系统常醒（v1 低功耗策略）。
  * @param   None
  * @retval  None
  */
void sdk_sleep_disable(void)
{
    system_sleep_disable();
}

/* ------------------------------ 射频增强 ------------------------------
 * FR800x-U SDK v2.2 的 patch_rf.o 提供 double rate 相关接口；启用后
 * 最小连接间隔可低于 BLE 默认的 7.5ms（键盘低延迟链路用）。
 * 注意：evt_time_min_slot_enable 所在的 patch.o 依赖未导出的
 * lld_con_evt_time_update_patch，调用会导致链接失败，故不使用。
 */
extern void double_rate_init(void) __attribute__((weak));
extern void double_rate_enable(void) __attribute__((weak));
extern void disenable_conn_param_check(void) __attribute__((weak));
extern void set_start_freq_step(float start_freq, float step) __attribute__((weak));

static bool s_fast_response;

/**
  * @fn      sdk_rf_fast_response_enable
  * @brief   按弱符号探测结果启用厂商快速响应（double rate / 关闭连接参数检查 / 频点步进）。
  * @param   None
  * @retval  true 表示已启用（连接间隔可低至 1.25ms），false 表示本包 SDK 未导出相关接口
  * @note    必须在 patch_init() 之后调用；本包库未导出时回落到 7.5ms 连接间隔。
  */
bool sdk_rf_fast_response_enable(void)
{
    if (double_rate_enable == 0) {
        LOG_I(BRIDGE_MOD_FRSDK, "fast response: not in sdk (7.5ms floor)");
        s_fast_response = false;
        return false;
    }

    if (disenable_conn_param_check != 0) {
        disenable_conn_param_check();
    }
    /* 频点/步进：SDK Guide §3 的带外接口（存在则按厂商示例设默认表） */
    if (set_start_freq_step != 0) {
        set_start_freq_step(2404.5f, 2.0f);
    }

    if (double_rate_init != 0) {
        double_rate_init();
    }
    double_rate_enable();      /* 必须在 patch_init() 之后调用 */
    s_fast_response = true;
    LOG_I(BRIDGE_MOD_FRSDK, "fast response: enabled (1.25ms floor)");
    return true;
}

/**
  * @fn      sdk_rf_fast_response_supported
  * @brief   查询快速响应是否已成功启用。
  * @param   None
  * @retval  true 表示当前处于快速响应（低连接间隔）模式
  */
bool sdk_rf_fast_response_supported(void)
{
    return s_fast_response;
}

/**
  * @fn      sdk_rf_set_tx_power_max
  * @brief   把射频发射功率设为 SDK 支持的最大档（+4dBm）。
  * @param   None
  * @retval  None
  * @note    SDK Guide §4：本库只有兼容版接口，按最大档设置。
  */
void sdk_rf_set_tx_power_max(void)
{
    /* SDK Guide §4：本库只有兼容版接口，按最大档设置 */
    system_set_tx_power(RF_TX_POWER_POS_4dBm);
}
