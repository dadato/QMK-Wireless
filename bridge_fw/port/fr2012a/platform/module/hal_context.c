/**
  ******************************************************************************
  * @file    hal_context.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧模组平台层的 HAL 实现。
  *          把 driver_* 驱动封装成 hal_xxx_ops_t 函数表，向上层提供串口、ADC、
  *          GPIO、Flash、看门狗、射频测试、系统与电源的统一访问入口。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "hal_context.h"

#include <string.h>

#include "config.h"
#include "driver_gpio.h"
#include "driver_dma.h"
#include "driver_uart_ex.h"
#include "driver_adc.h"
#include "driver_flash.h"
#include "driver_wdt.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "plf.h"

/* ------------------------------ 文件职责说明 ------------------------------ */

/*
 * HAL 实现 —— 唯一允许调用 driver_* 的编译单元。
 * 应用层和领域层的每一次硬件访问，
 * 都经过本文件末尾那张函数表。
 */

/* --------------------------- Flash 驱动返回值约定 --------------------------- */

/*
 * FR800x flash 驱动的返回值约定
 * （对照出厂驱动映像 0x11001FB0 / 0x11001FF4 逐条核实：
 * 执行成功的路径以 MOVS r0,#1 结束，被拒的路径是 MOVS r0,#0）：
 *
 *   flash_write() / flash_erase()  1 = 操作已执行
 *                                  0 = 被拒（地址或长度超出 flash 范围）
 *                                      或被跳过 —— 这不是错误码
 *   flash_read()                   永远返回 0；它根本不报状态
 *
 * 所以拿 "== 0" 去判断，结论正好是反的：每次擦除都看着像失败，
 * 模式记录从来没被写进去（扇区一直保持擦除态），
 * 于是每次开机都重新加载 0xFF 的默认值 ——
 * 切过的 BLE 通道或工作模式，在紧接着的那次复位里就静默丢了。
 */

/* ----------------------------- 串口中断优先级 ----------------------------- */

/*
 * UART 接收中断的优先级低于 BLE 协议栈的射频／定时器中断，
 * 但仍明显高于应用主循环；16 字节 FIFO 足够吸收这段延迟。
 */
#define HAL_UART_RX_IRQ_PRIORITY 2u

/* ------------------------------- 串口 -------------------------------- */

/*
 * 收和发刻意用了不同的传输方式。
 *
 * 发送：一次调用就是一整帧连续数据，所以 DMA 最合适 ——
 *     突发移位输出的过程中内核从不阻塞。
 * 接收：对端发来的是变长 V2 帧（11..74 字节）。定长 DMA 块
 *     只有整块填满才会报一次突发，于是短帧
 *     （SET_BATTERY_STATUS 是 13 字节、ACK 是 14 字节）
 *     会永远堵在缓冲里。接收因此走 UART 接收中断：
 *     每次进入都把硬件 FIFO 排空，一帧到齐就立刻交付，
 *     与它的长度无关。
 */
static UART_HandleTypeDef s_hal_uart;
static DMA_HandleTypeDef  s_hal_uart_dma_tx;

/*
 * DMA 的 TFR=0 表示「没有已完成的传输」，
 * 这同时也是第一次启动 DMA 之前的空闲状态。
 * 用一个显式的在途标志跟踪，才能避免空闲的串口被永久误判成忙。
 */
static volatile bool s_uart_tx_in_flight = false;

/* 诊断量：在 J-Link 运行时快照里可见，不用时零成本。 */
static volatile uint32_t s_uart_rx_byte_count = 0u;
static volatile uint32_t s_uart_rx_irq_count  = 0u;

static hal_uart_rx_cb_t      s_uart_rx_cb = NULL;
static void                 *s_uart_rx_ctx = NULL;
static hal_uart_tx_done_cb_t s_uart_tx_cb = NULL;
static void                 *s_uart_tx_ctx = NULL;

/**
  * @fn      hal_uart_init
  * @brief   初始化协议串口，并把接收、发送通路分别挂到中断与 TX DMA 上。
  * @param   baudrate: 目标波特率（本工程使用 921600）
  * @retval  true 表示初始化成功；false 表示 uart_init_ex() 配置失败
  * @note    串口引脚由 pin_map.h 中的 FR_UART_USE_PA01 选择：
  *          FR_UART_USE_PA01 为 1 时使用 UART0（PA0/PA1，复用功能号 4），
  *          为 0 时使用 UART1（PD6=RX、PD7=TX，复用功能号 5）。
  *          时钟使能、DMA 请求号、中断向量三条分支必须同步切换。
  */
static bool hal_uart_init(uint32_t baudrate)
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

    gpio_cfg.Pin       = FR_UART_PIN_MASK;
    gpio_cfg.Mode      = GPIO_MODE_AF_PP;
    gpio_cfg.Pull      = GPIO_PULLUP;
#if FR_UART_USE_PA01
    gpio_cfg.Alternate = GPIO_FUNCTION_4;
#else
    gpio_cfg.Alternate = GPIO_FUNCTION_5;
#endif
    gpio_init((enum_GPIOx_t)FR_UART_PORT, &gpio_cfg);

    memset(&s_hal_uart, 0, sizeof(s_hal_uart));
#if FR_UART_USE_PA01
    s_hal_uart.UARTx = Uart0;
#else
    s_hal_uart.UARTx = Uart1;
#endif
    s_hal_uart.Init.BaudRate   = baudrate;
    s_hal_uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    s_hal_uart.Init.StopBits   = UART_STOPBITS_1;
    s_hal_uart.Init.Parity     = UART_PARITY_NONE;
    s_hal_uart.Init.FIFO_Mode  = UART_FIFO_ENABLE;
    if (!uart_init_ex(&s_hal_uart)) {
        return false;
    }

        /*
     * 触发阈值设 0 = 「FIFO 里至少有 1 个字节」。中断是电平触发的，
     * 而处理函数会把数据全部排空，所以不会有字节在等一个短帧
     * 永远达不到的阈值。
     * 这个宏展开后是 `handle->field`，因此 handle 必须加括号。
     */
    __UART_RxFIFO_THRESHOLD((&s_hal_uart), 0);

#if FR_UART_USE_PA01
    __DMA_REQ_ID_UART0_TX(1);
#else
    __DMA_REQ_ID_UART1_TX(1);
#endif

    memset(&s_hal_uart_dma_tx, 0, sizeof(s_hal_uart_dma_tx));
    s_hal_uart_dma_tx.Channel = DMA_Channel0;
    s_hal_uart_dma_tx.Init.Data_Flow        = DMA_M2P_DMAC;
    s_hal_uart_dma_tx.Init.Request_ID       = 1;
    s_hal_uart_dma_tx.Init.Source_Inc       = DMA_ADDR_INC_INC;
    s_hal_uart_dma_tx.Init.Desination_Inc   = DMA_ADDR_INC_NO_CHANGE;
    s_hal_uart_dma_tx.Init.Source_Width     = DMA_TRANSFER_WIDTH_8;
    s_hal_uart_dma_tx.Init.Desination_Width = DMA_TRANSFER_WIDTH_8;
    dma_init(&s_hal_uart_dma_tx);

    s_uart_tx_in_flight  = false;
    s_uart_rx_byte_count = 0u;
    s_uart_rx_irq_count  = 0u;

        /*
     * 把接收中断挂上：从此以后字节自己落进链路环缓冲，
     * 主循环不需要任何轮询。
     */
    __UART_INT_RX_ENABLE(s_hal_uart.UARTx);
#if FR_UART_USE_PA01
    NVIC_SetPriority(UART0_IRQn, HAL_UART_RX_IRQ_PRIORITY);
    NVIC_EnableIRQ(UART0_IRQn);
#else
    NVIC_SetPriority(UART1_IRQn, HAL_UART_RX_IRQ_PRIORITY);
    NVIC_EnableIRQ(UART1_IRQn);
#endif
    return true;
}

/*
 * UART1 向量（见 boot_vectors.s: uart1_isr）。
 * 「达到阈值」和「字符超时」这两个中断号在这里含义相同：有字节在等。
 * 在循环里排空，可以把一整串字节压缩成一次中断，而不是每字节一次。
 */
/**
  * @fn      uart0_isr
  * @brief   协议串口接收中断服务程序（FR_UART_USE_PA01 为 1 时使用 UART0 向量）。
  *          把硬件 FIFO 一次排空，并逐字节交给上层注册的回调。
  * @param   None
  * @retval  None
  * @note    该向量实际名字为 uart1_isr 的分支见下方 #else。
  */
#if FR_UART_USE_PA01
void uart0_isr(void)
#else
void uart1_isr(void)
#endif
{
    struct_UART_t *uart = s_hal_uart.UARTx;

    ++s_uart_rx_irq_count;
    while ((__UART_GET_STATUS(uart) & STATUS_DR) != 0u) {
        uint8_t byte = (uint8_t)uart->DATA_DLL.DATA;
        ++s_uart_rx_byte_count;
        if (s_uart_rx_cb != NULL) {
            s_uart_rx_cb(s_uart_rx_ctx, byte);
        }
    }
}

/**
  * @fn      hal_uart_start_receive
  * @brief   使能协议串口的接收中断（重复调用是幂等的）。
  * @param   None
  * @retval  恒为 true
  */
static bool hal_uart_start_receive(void)
{
        /*
     * 接收在整个固件生命周期里一直挂着；
     * 重复挂载是幂等的，这样初始化和故障恢复能共用同一条代码路径。
     */
    __UART_INT_RX_ENABLE(s_hal_uart.UARTx);
    return true;
}

/**
  * @fn      hal_uart_send
  * @brief   启动一次 UART TX DMA 传输，把整帧数据从内存搬到串口数据寄存器。
  * @param   data: 待发送数据首地址
  * @param   length: 待发送字节数
  * @retval  实际受理的字节数；0 表示长度为 0 或上一帧仍在途
  * @note    完成事件由 hal_uart_poll_tx_complete() 在主循环里回收。
  */
static uint16_t hal_uart_send(const uint8_t *data, uint16_t length)
{
    if (length == 0u || s_uart_tx_in_flight) {
        return 0u;
    }
    if (dma_get_tfr_Status(DMA_Channel0)) {
        dma_clear_tfr_Status(DMA_Channel0);
    }
    s_uart_tx_in_flight = true;
    dma_start(&s_hal_uart_dma_tx,
              (uint32_t)data,
              (uint32_t)&s_hal_uart.UARTx->DATA_DLL.DATA,
              length,
              DMA_BURST_LEN_1, DMA_BURST_LEN_1);
    return length;
}

/**
  * @fn      hal_uart_is_send_busy
  * @brief   查询串口发送是否仍在进行。
  * @param   None
  * @retval  true 表示 DMA 在途或发送保持寄存器／移位寄存器尚未空
  */
static bool hal_uart_is_send_busy(void)
{
    return s_uart_tx_in_flight ||
           ((__UART_GET_STATUS(s_hal_uart.UARTx) & STATUS_TEMT) == 0u);
}

/**
  * @fn      hal_uart_register_rx_cb
  * @brief   注册串口接收回调，中断里每收到一个字节就调用一次。
  * @param   cb: 接收回调函数指针
  * @param   ctx: 回调透传的上下文指针
  * @retval  None
  */
static void hal_uart_register_rx_cb(hal_uart_rx_cb_t cb, void *ctx)
{
    s_uart_rx_cb = cb;
    s_uart_rx_ctx = ctx;
}

/**
  * @fn      hal_uart_register_tx_done_cb
  * @brief   注册发送完成回调，一次 TX DMA 传输结束后由轮询函数触发。
  * @param   cb: 发送完成回调函数指针
  * @param   ctx: 回调透传的上下文指针
  * @retval  None
  */
static void hal_uart_register_tx_done_cb(hal_uart_tx_done_cb_t cb, void *ctx)
{
    s_uart_tx_cb = cb;
    s_uart_tx_ctx = ctx;
}

/* 由应用主循环调用；把一次 TX DMA 完成翻译成回调。 */
/**
  * @fn      hal_uart_poll_tx_complete
  * @brief   轮询 TX DMA 的完成标志，把一次传输完成翻译成发送完成回调。
  * @param   None
  * @retval  None
  * @note    必须由应用主循环周期性调用，DMA 完成不会自己触发回调。
  */
void hal_uart_poll_tx_complete(void)
{
    if (!s_uart_tx_in_flight || !dma_get_tfr_Status(DMA_Channel0)) {
        return;
    }
    dma_clear_tfr_Status(DMA_Channel0);
    s_uart_tx_in_flight = false;
    if (s_uart_tx_cb != NULL) {
        s_uart_tx_cb(s_uart_tx_ctx);
    }
}

/* --------------------------------- ADC 采样 --------------------------------- */

/**
  * @fn      hal_adc_init
  * @brief   初始化电池电压采样用的 ADC 通道。
  * @param   None
  * @retval  恒为 true
  * @note    采样脚为 GPIO_D 的 bit1（复用功能 8，归 CPU 域），
  *          采样通道 ADC_CHANNEL_7，参考电压 1.2V，FIFO 使能。
  */
static bool hal_adc_init(void)
{
    adc_InitParameter_t cfg;
    GPIO_InitTypeDef gpio_cfg;

    __SYSTEM_ADC_CLK_ENABLE();
    pmu_set_pin_to_CPU((enum system_port_t)3u, 1u);
    memset(&gpio_cfg, 0, sizeof(gpio_cfg));
    gpio_cfg.Pin = 1u;
    gpio_cfg.Mode = GPIO_MODE_AF_PP;
    gpio_cfg.Pull = GPIO_NOPULL;
    gpio_cfg.Alternate = GPIO_FUNCTION_8;
    gpio_init(GPIO_D, &gpio_cfg);
    memset(&cfg, 0, sizeof(cfg));
    cfg.ADC_CLK_DIV = 5u;
    cfg.ADC_SetupDelay = 80u;
    cfg.ADC_Reference = ADC_REF_1P2V;
    cfg.FIFO_Enable = FIFO_ENABLE;
    cfg.FIFO_AlmostFullLevel = 10u;
    adc_init(cfg);
    adc_Channel_ConvertConfig(ADC_CHANNEL_7);
    adc_convert_enable();
    return true;
}

/**
  * @fn      hal_adc_read_raw
  * @brief   读出 ADC FIFO 里已有的采样码并取平均值。
  * @param   out_raw: 输出参数，返回平均后的原始采样码
  * @retval  true 表示至少取到一个采样；false 表示 FIFO 为空
  */
static bool hal_adc_read_raw(uint16_t *out_raw)
{
    uint32_t sum = 0u;
    uint8_t count = 0u;

    /* 有界排空FIFO，零码也是有效采样，不能当作无数据。 */
    while (count < 32u && !(adc_get_fifo_Status() & FIFO_EMPTY)) {
        sum += adc_get_data();
        ++count;
    }
    if (count == 0u) {
        return false;
    }
    *out_raw = (uint16_t)(sum / count);
    return true;
}

/**
  * @fn      hal_adc_stop
  * @brief   停止 ADC 转换并关闭 ADC 电源，把采样脚恢复成普通输入。
  * @param   None
  * @retval  None
  */
static void hal_adc_stop(void)
{
    GPIO_InitTypeDef gpio_cfg;

    adc_convert_disable();
    pmu_adc_power_control(false);
    memset(&gpio_cfg, 0, sizeof(gpio_cfg));
    gpio_cfg.Pin = 1u;
    gpio_cfg.Mode = GPIO_MODE_INPUT;
    gpio_cfg.Pull = GPIO_NOPULL;
    gpio_init(GPIO_D, &gpio_cfg);
}

/* --------------------------------- GPIO 访问 -------------------------------- */

/*
 * 当前归 PMU 域所有的引脚。需要这份记录是因为：
 * 读一只脚要按它归谁管去访问不同的寄存器块，
 * 而调用方手里只有一个 pin_id。
 */
static uint32_t s_pmu_pins;

/**
  * @fn      hal_gpio_init
  * @brief   初始化 GPIO 控制器时钟，供后续引脚配置使用。
  * @param   None
  * @retval  恒为 true
  */
static bool hal_gpio_init(void)
{
    __SYSTEM_GPIO_CLK_ENABLE();
    return true;
}

/*
 * enum_Pull_t（CPU）和 enum system_port_pull_t（PMU）的取值顺序不一致：
 * CPU 是 NOPULL/PULLUP/PULLDOWN，PMU 是 PULL_UP/PULL_DOWN/PULL_NONE。
 * 所以这里做显式映射而不是直接强转 —— 这就是它存在的原因。
 */
/**
  * @fn      map_cpu_pull
  * @brief   把平台无关的上下拉标志翻译成 CPU 域的 GPIO 上下拉取值。
  * @param   pull: PIN_FLAG_PULL_UP / PIN_FLAG_PULL_DOWN / 其它
  * @retval  GPIO_PULLUP、GPIO_PULLDOWN 或 GPIO_NOPULL
  */
static uint32_t map_cpu_pull(uint8_t pull)
{
    switch (pull) {
    case PIN_FLAG_PULL_UP:
        return GPIO_PULLUP;
    case PIN_FLAG_PULL_DOWN:
        return GPIO_PULLDOWN;
    default:
        return GPIO_NOPULL;
    }
}

/**
  * @fn      map_pmu_pull
  * @brief   把平台无关的上下拉标志翻译成 PMU 域的上下拉枚举。
  * @param   pull: PIN_FLAG_PULL_UP / PIN_FLAG_PULL_DOWN / 其它
  * @retval  GPIO_PULL_UP、GPIO_PULL_DOWN 或 GPIO_PULL_NONE
  */
static enum system_port_pull_t map_pmu_pull(uint8_t pull)
{
    switch (pull) {
    case PIN_FLAG_PULL_UP:
        return GPIO_PULL_UP;
    case PIN_FLAG_PULL_DOWN:
        return GPIO_PULL_DOWN;
    default:
        return GPIO_PULL_NONE;
    }
}

/**
  * @fn      hal_gpio_apply
  * @brief   按 pin_setup_t 描述，把单个引脚配置成 GPIO 或外设复用功能。
  * @param   setup: 引脚配置描述（pin_id、归属域、复用功能、方向、上下拉、电平）
  * @retval  true 表示配置成功；false 表示描述为空或 pin_id 越界
  * @note    owner 为 PIN_FLAG_OWNER_PMU 时引脚交给 PMU 域并做 PMU 侧复用、
  *          上下拉与方向配置；否则交回 CPU 域使用 gpio_init() 配置。
  */
static bool hal_gpio_apply(const pin_setup_t *setup)
{
    uint8_t port;
    uint8_t bit;
    uint8_t pin_mask;
    GPIO_InitTypeDef gpio_cfg;

    if (setup == NULL || setup->pin_id > PIN_MAP_ID_MAX) {
        return false;
    }
    port = PIN_MAP_PORT_OF(setup->pin_id);
    bit = PIN_MAP_BIT_OF(setup->pin_id);
    if (port >= PIN_MAP_PORT_COUNT) {
        return false;
    }
    pin_mask = (uint8_t)(1u << bit);

    /* ① 先配功能复用：下面所有步骤都是把这只脚当 GPIO 用。 */
    system_set_port_mux(port, bit, setup->func);

    if (setup->owner == PIN_FLAG_OWNER_PMU) {
                /*
         * PMU 域在 CPU 关掉之后仍保持引脚状态，
         * 这正是充电采样和任何唤醒源所需要的。
         */
        pmu_set_pin_to_PMU((enum system_port_t)port, pin_mask);
                /*
         * PMU 对每只脚还有它自己的一套 2 位功能复用（PMU_REG_PD_PORTx_MUX），
         * 上面的系统级复用碰不到它。不处理的话，
         * 一只 PMU 复用默认复位成 PWM/键盘扫描的脚根本不是 GPIO，
         * 读回来的电平毫无意义。这里只支持 GPIO。
         */
        pmu_set_pin_mux((enum system_port_t)port, (enum system_port_bit_t)bit,
                        PMU_PIN_FUNC_GPIO);
        pmu_set_pin_pull((enum system_port_t)port, pin_mask, map_pmu_pull(setup->pull));
                /*
         * 注意：GPIO_DIR_IN 是 1、GPIO_DIR_OUT 是 0 ——
         * 和线上编码正好相反，所以这里写显式分支而不是强转。
         */
        pmu_set_pin_dir((enum system_port_t)port, pin_mask,
                        setup->is_output ? GPIO_DIR_OUT : GPIO_DIR_IN);
        if (setup->is_output) {
            pmu_set_gpio_value((enum system_port_t)port, pin_mask, setup->level);
        }
        s_pmu_pins |= (1uL << setup->pin_id);
        return true;
    }

    pmu_set_pin_to_CPU((enum system_port_t)port, pin_mask);
    s_pmu_pins &= ~(1uL << setup->pin_id);

    memset(&gpio_cfg, 0, sizeof(gpio_cfg));
    gpio_cfg.Pin = pin_mask;
    gpio_cfg.Pull = map_cpu_pull(setup->pull);
    if (setup->func == PIN_MAP_FUNC_GPIO) {
        gpio_cfg.Mode = setup->is_output ? GPIO_MODE_OUTPUT_PP : GPIO_MODE_INPUT;
        gpio_cfg.Alternate = GPIO_FUNCTION_0;
    } else {
                /*
         * 复用功能：方向和上下拉归外设（ADC、UART……）所有，
         * 所以这里只有上面的复用配置有意义。
         */
        gpio_cfg.Mode = GPIO_MODE_AF_PP;
        gpio_cfg.Alternate = setup->func;
    }
    gpio_init((enum_GPIOx_t)port, &gpio_cfg);
    if (setup->is_output) {
        gpio_write_pin((enum_GPIOx_t)port, pin_mask,
                       setup->level ? GPIO_PIN_SET : GPIO_PIN_CLEAR);
    }
    return true;
}

/* 基于 pin_id 的读，两个域都能用。 */
/**
  * @fn      hal_gpio_read
  * @brief   按 pin_id 读取引脚电平，自动区分 PMU 域与 CPU 域。
  * @param   pin_id: 由 PIN_MAP_ID() 生成的引脚编号
  * @retval  true 表示高电平；false 表示低电平或引脚号越界
  */
static bool hal_gpio_read(uint8_t pin_id)
{
    uint8_t port;
    uint8_t bit;

    if (pin_id > PIN_MAP_ID_MAX) {
        return false;
    }
    port = PIN_MAP_PORT_OF(pin_id);
    bit = PIN_MAP_BIT_OF(pin_id);
    if (port >= PIN_MAP_PORT_COUNT) {
        return false;
    }
    if ((s_pmu_pins & (1uL << pin_id)) != 0uL) {
        return pmu_get_gpio_value((enum system_port_t)port, bit) != 0u;
    }
    /* CPU 域的脚没有单脚读，驱动只暴露整端口字节。 */
    return (uint8_t)(gpio_read_group((enum_GPIOx_t)port) & (1u << bit)) != 0u;
}

/**
  * @fn      hal_gpio_write
  * @brief   按 pin_id 输出引脚电平，自动区分 PMU 域与 CPU 域。
  * @param   pin_id: 由 PIN_MAP_ID() 生成的引脚编号
  * @param   level: 0 输出低电平，非 0 输出高电平
  * @retval  true 表示已写入；false 表示引脚号越界
  */
static bool hal_gpio_write(uint8_t pin_id, uint8_t level)
{
    uint8_t port;
    uint8_t bit;

    if (pin_id > PIN_MAP_ID_MAX) {
        return false;
    }
    port = PIN_MAP_PORT_OF(pin_id);
    bit = PIN_MAP_BIT_OF(pin_id);
    if (port >= PIN_MAP_PORT_COUNT) {
        return false;
    }
    if ((s_pmu_pins & (1uL << pin_id)) != 0uL) {
        pmu_set_gpio_value((enum system_port_t)port, (uint8_t)(1u << bit), level ? 1u : 0u);
        return true;
    }
    gpio_write_pin((enum_GPIOx_t)port, (uint8_t)(1u << bit),
                   level ? GPIO_PIN_SET : GPIO_PIN_CLEAR);
    return true;
}

/* -------------------------------- Flash 访问 ------------------------------- */

/**
  * @fn      hal_flash_read
  * @brief   从内部 Flash 读取数据到缓冲区。
  * @param   address: Flash 起始地址
  * @param   buffer: 目的缓冲区
  * @param   length: 读取字节数
  * @retval  恒为 true（驱动不返回读取状态，由上层回读比对校验）
  */
static bool hal_flash_read(uint32_t address, uint8_t *buffer, uint16_t length)
{
        /*
     * 驱动不提供读取状态；
     * bond_store 是拿回读出来的记录和刚写进去的内容比对，
     * 那才是真正有意义的校验。
     */
    flash_read(address, length, buffer);
    return true;
}

/**
  * @fn      hal_flash_write
  * @brief   向内部 Flash 写入一段数据（写入前须已擦除）。
  * @param   address: 目标 Flash 地址
  * @param   buffer: 源数据缓冲区
  * @param   length: 写入字节数
  * @retval  true 表示驱动执行了写操作；false 表示地址或长度越界被拒
  */
static bool hal_flash_write(uint32_t address, const uint8_t *buffer, uint16_t length)
{
    return flash_write(address, length, (uint8_t *)buffer) != 0u;
}

/**
  * @fn      hal_flash_erase
  * @brief   擦除内部 Flash 的一段区域（按扇区对齐）。
  * @param   address: 擦除起始地址
  * @param   length: 擦除长度
  * @retval  true 表示驱动执行了擦除；false 表示地址或长度越界被拒
  */
static bool hal_flash_erase(uint32_t address, uint32_t length)
{
    return flash_erase(address, length) != 0u;
}

/* --------------------------------- 看门狗 ------------------------------ */

/*
 * 看门狗装上了，却永远不可能真正触发。
 *
 * hal_wdt_init() 原来是个只返回 true 的空壳，而 app_init() 只调到
 * hal_wdt_enable()，所以 wdt_init() 从来没被调用过。
 * wdt_Enable() 除了置 PMU_WTD_CTRL_EN 什么都不设：
 * 计数器和超时寄存器留着复位默认值，而更要命的是 ——
 * 它把 PMU_REG_RST_CTRL 里的 PMU_WTD_RST_DIS 留着了。
 * 复位输出默认是关掉的，而只有 wdt_init() 会清那一位。
 * 于是看门狗在计数、主循环在喂它，却在任何情况下都无法复位芯片。
 *
 * 这不是理论推演：2026-12-11 那天，RF 核的系统节拍停止推进
 * （tick_ms 卡在 210027，最后一帧 STATUS 停在 210000），
 * 并且死了十二分钟以上。没有任何东西能把它救回来 ——
 * 看门狗不行，主控的串口流量也不行 ——
 * 只有一次硬件复位才让链路恢复。
 * 如果看门狗是真能用的，那本该只是 5 秒的一次闪断。
 *
 * wdt_init() 是唯一会设 WdtCount、设 Timeout、
 * 并清 PMU_WTD_RST_DIS 的入口，
 * 所以 HAL 的两个入口都绕到它上面。
 * 32 kHz × 5 秒与厂商 demo（code/wdt_demo.c）一致。
 * 主循环每一轮都重新喂，而循环里最长的那次调用（ble_stack_schedule）
 * 比这个超时短好几个数量级，所以正常运行中不可能误触发。
 */
#define HAL_WDT_COUNT      (32000u * 5u)
#define HAL_WDT_TIMEOUT    0xFFu

static bool s_hal_wdt_configured;

/**
  * @fn      hal_wdt_start
  * @brief   用固定参数真正配置并启动 PMU 看门狗。
  * @param   None
  * @retval  None
  * @note    32 kHz × 5 秒、到期直接复位而不用中断，
  *          并且会清掉 PMU_WTD_RST_DIS，让复位输出真正有效。
  */
static void hal_wdt_start(void)
{
    wdt_Init_t cfg;

    cfg.WdtCount   = HAL_WDT_COUNT;
    cfg.Timeout    = HAL_WDT_TIMEOUT;
    cfg.IRQ_Enable = WDT_IRQ_DISABLE;   /* 到期即复位，不用中断 */
    wdt_init(cfg);
    s_hal_wdt_configured = true;
}

/**
  * @fn      hal_wdt_init
  * @brief   看门狗初始化入口，直接转调 hal_wdt_start()。
  * @param   None
  * @retval  恒为 true
  */
static bool hal_wdt_init(void)
{
    hal_wdt_start();
    return true;
}

/**
  * @fn      hal_wdt_feed
  * @brief   喂狗：把看门狗计数器重新装载。
  * @param   None
  * @retval  None
  */
static void hal_wdt_feed(void)
{
    /* 只能用 wdt_Refresh()：它读 WTD_CTRL 后置 CLR 写回、延时、再清 CLR，
     * 这一步才真正把计数重新装载；直接写计数寄存器（wdt_Set_Count）
     * 不会重载，5 秒后照样触发复位。 */
    wdt_Refresh();
}

/**
  * @fn      hal_wdt_enable
  * @brief   使能看门狗；若尚未配置过，则先按默认参数完成配置。
  * @param   None
  * @retval  None
  */
static void hal_wdt_enable(void)
{
        /*
     * app_init() 只调 enable() 不调 init()，
     * 所以配置必须在这里做，否则永远不会发生。
     */
    if (!s_hal_wdt_configured) {
        hal_wdt_start();
    } else {
        wdt_Enable();
    }
}

/**
  * @fn      hal_wdt_disable
  * @brief   关闭看门狗，深睡前调用以免睡眠期间被复位。
  * @param   None
  * @retval  None
  */
static void hal_wdt_disable(void) { wdt_Disable(); }

/* -------------------------------- 系统 --------------------------------- */

/**
  * @fn      hal_system_get_unique_id
  * @brief   读取芯片唯一 ID（6 字节），用作 BLE 公共地址的素材。
  * @param   out: 输出缓冲区，长度为 6 字节
  * @retval  None
  */
static void hal_system_get_unique_id(uint8_t out[6])
{
    system_get_unique_ID(out);
}

/**
  * @fn      hal_system_reset
  * @brief   请求整机软复位。
  * @param   reason: 复位原因码，供复位后诊断使用
  * @retval  None
  */
static void hal_system_reset(uint32_t reason)
{
    platform_reset(reason);
}

/* g_tick_ms 由应用层的 Timer0 中断服务程序累加。 */
extern volatile uint32_t g_tick_ms;
/**
  * @fn      hal_system_get_tick_ms
  * @brief   返回自开机以来的毫秒计数。
  * @param   None
  * @retval  当前 ms tick（由 Timer0 中断累加）
  */
static uint32_t hal_system_get_tick_ms(void)
{
    return g_tick_ms;
}

/* -------------------------------- 电源 --------------------------------- */

/**
  * @fn      hal_power_disable_sleep
  * @brief   禁止系统进入睡眠。
  * @param   None
  * @retval  None
  */
static void hal_power_disable_sleep(void) { system_sleep_disable(); }
/**
  * @fn      hal_power_enable_sleep
  * @brief   允许系统进入睡眠。
  * @param   None
  * @retval  None
  */
static void hal_power_enable_sleep(void)  { system_sleep_enable(); }
/**
  * @fn      hal_power_sleep_if_idle
  * @brief   空闲时尝试睡眠的钩子，本平台实现为空操作。
  * @param   None
  * @retval  None
  */
static void hal_power_sleep_if_idle(void)
{
        /*
     * 睡眠决策需要 BLE 协议栈；
     * 由应用层代为处理，避免出现 driver_ → 协议栈 的依赖。
     * 这里保持空操作。
     */
}

/* ------------------------------ 函数表装配 ------------------------------ */

static const hal_uart_ops_t s_hal_uart_ops = {
    hal_uart_init,
    hal_uart_start_receive,
    hal_uart_send,
    hal_uart_is_send_busy,
    hal_uart_register_rx_cb,
    hal_uart_register_tx_done_cb,
};

static const hal_adc_ops_t s_hal_adc_ops = {
    hal_adc_init,
    hal_adc_read_raw,
    hal_adc_stop,
    NULL, /* read_calibrated_mv：用原始码 + 公式换算 */
};

/*
 * SDK 的 STACK 库提供未在公开头文件声明的低层测试入口。
 * 签名由 patch_rf.o 反汇编确认：通道、低 6 位功率码、模式 0。
 * 进入/退出测试后由领域层安排软复位，把完整 BLE 栈恢复到持久化模式。
 */
extern void rf_tx_test_without_payload_continuous(uint8_t channel,
                                                  uint8_t tx_power_code,
                                                  uint8_t mode);
extern void rf_tx_test_stop(void);

/* 支持的发射功率档位（dBm），下标与 SDK 的 rf_tx_power_t 枚举值一一对应。 */
static const int8_t s_rf_tx_power_dbms[] = {
    -10, -4, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
};

/**
  * @fn      hal_rf_test_start_cw
  * @brief   启动指定通道、指定功率的连续波（CW）射频测试。
  * @param   channel: BLE 信道号，合法范围 0..39
  * @param   power_dbm: 期望发射功率（dBm），须在上表档位之内
  * @retval  true 表示已启动；false 表示信道或功率档位不被支持
  */
static bool hal_rf_test_start_cw(uint8_t channel, int8_t power_dbm)
{
    uint8_t i;
    uint8_t code;

    if (channel >= 40u) {
        return false;
    }
    for (i = 0u; i < (uint8_t)(sizeof(s_rf_tx_power_dbms) /
                               sizeof(s_rf_tx_power_dbms[0])); ++i) {
        if (s_rf_tx_power_dbms[i] == power_dbm) {
            system_set_tx_power((enum rf_tx_power_t)i);
            /* 测试入口只填功率寄存器低 6 位，高 2 位沿用 SDK 校准结果。 */
            code = (uint8_t)((*(volatile uint8_t *)0x50024074u) & 0x3Fu);
            rf_tx_test_without_payload_continuous(channel, code, 0u);
            return true;
        }
    }
    return false;
}

/**
  * @fn      hal_rf_test_stop
  * @brief   停止连续波射频测试。
  * @param   None
  * @retval  None
  */
static void hal_rf_test_stop(void)
{
    rf_tx_test_stop();
}

static const hal_rf_test_ops_t s_hal_rf_test_ops = {
    hal_rf_test_start_cw,
    hal_rf_test_stop,
};

static const hal_gpio_ops_t s_hal_gpio_ops = {
    hal_gpio_init,
    hal_gpio_apply,
    hal_gpio_read,
    hal_gpio_write,
};

static const hal_flash_ops_t s_hal_flash_ops = {
    hal_flash_read,
    hal_flash_write,
    hal_flash_erase,
};

static const hal_wdt_ops_t s_hal_wdt_ops = {
    hal_wdt_init,
    hal_wdt_feed,
    hal_wdt_enable,
    hal_wdt_disable,
};

static const hal_power_ops_t s_hal_power_ops = {
    NULL, /* 进入睡眠钩子 */
    NULL, /* 退出睡眠钩子 */
    hal_power_disable_sleep,
    hal_power_enable_sleep,
    hal_power_sleep_if_idle,
};

static const hal_system_ops_t s_hal_system_ops = {
    hal_system_get_unique_id,
    hal_system_reset,
    hal_system_get_tick_ms,
};

/**
  * @fn      platform_hal_init
  * @brief   把各子系统操作表装配进 hal_context_t，向上层提供 HAL 入口。
  * @param   hal: 待填充的 HAL 上下文
  * @retval  None
  * @note    hal 为 NULL 时直接返回，不做任何装配。
  */
void platform_hal_init(hal_context_t *hal)
{
    if (hal == NULL) {
        return;
    }
    hal->uart   = &s_hal_uart_ops;
    hal->gpio   = &s_hal_gpio_ops;
    hal->adc    = &s_hal_adc_ops;
    hal->rf_test = &s_hal_rf_test_ops;
    hal->flash  = &s_hal_flash_ops;
    hal->wdt    = &s_hal_wdt_ops;
    hal->power  = &s_hal_power_ops;
    hal->system = &s_hal_system_ops;
}
