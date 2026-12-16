/* FR2012A（FreqChip FR800x，Cortex-M3）SDK 原语实现
 *
 * 本文件封装系统、UART、GPIO、Flash、低功耗与射频原语。
 * SDK 头也用于本芯片的 BLE/GATT/HID/USB 及 boot 适配文件，并非仅在此处引用；
 * 通用上层通过 bridge_fr2012a_sdk.h 使用这些原语，不直接依赖厂商寄存器类型。
 */
#include <string.h>

#include "plf.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_gpio.h"
#include "driver_uart.h"
#include "driver_uart_ex.h"
#include "driver_flash.h"
#include "driver_wdt.h"
#include "ble_stack.h"
#include "jump_table.h"
#include "sys_utils.h"

#include "app_config.h"
#include "bridge_fr2012a_sdk.h"
#include "bridge_uart.h"
#include "bridge_log.h"
#include "bridge_board.h"

#define BRIDGE_MOD_FRSDK "frsdk"

/* 与 app_config.h 保持一致：5 = 96MHz（BLE 库要求） */
#ifndef FR_SYSTEM_CLOCK_SEL
#define FR_SYSTEM_CLOCK_SEL 5u
#endif

/* NV / MAC 分区（512KB Flash，避开 BLE 栈的 0x7D000/0x7E000/0x7F000） */
#define FR_NV_BASE      0x7A000u
#define FR_MAC_BASE     0x7B000u
#define FR_SECTOR_SIZE  0x1000u

/* ============================ 系统 / 时间 ============================ */

static enum_GPIOx_t gpio_port(char p);

static uint32_t s_ms;
static uint32_t s_time_last;
static bool     s_tick_ready;
static uint8_t  s_test_mode;
static uint32_t s_test_diag;
static uint8_t  s_test_rf_gain;
static uint8_t  s_test_pa_rf;
static uint8_t  s_test_analog_pa;
static uint8_t  s_test_modulation;

/* 初始化 PMU、系统/GPIO 时钟和低速 RC 校准；无参数、无返回值。
 * 默认选择 5（96MHz）；QSPI 使用 128MHz 参考源、内部 Flash 四线读和分频值 0。
 * 完成后先禁止系统深睡，待 BLE 初始化且上层确认空闲后再由 sleep_poll 放行。 */
void sdk_sys_init(void)
{
    pmu_sub_init();
    system_set_clock(FR_SYSTEM_CLOCK_SEL);

    system_regs->mdm_qspi_cfg.qspi_ref_128m_en = 1;
    system_regs->mdm_qspi_cfg.qspi_ref_clk_sel = 1;
    system_enable_internal_flash_q_read(0x01);
    system_set_internal_flash_clock_div(0);

    __SYSTEM_GPIO_CLK_ENABLE();

    NVIC_EnableIRQ(PMU_IRQn);
    pmu_calibration_start(PMU_CALI_SEL_RCLFOSC, LP_RC_CALIB_CNT);
    system_sleep_disable();
}

/* 在 BLE 栈初始化后首次采样连续毫秒时基；无参数、无返回值，重复调用不清零。
 * 时基由栈在睡眠恢复后补偿，不创建每毫秒唤醒的 os_timer。 */
void sdk_tick_init(void)
{
    if (!s_tick_ready) {
        s_time_last = system_get_curr_time();
        s_tick_ready = true;
    }
}

/* 返回自 tick_init 后累计的毫秒数（uint32_t 自然回绕）；无参数。
 * 临界区保护读取/累加，BLE 原始计数按 0x05000000 回绕修正一次；
 * 两次采样间隔须小于一个原始周期，未初始化时返回当前累计值（初始为 0）。 */
uint32_t sdk_millis(void)
{
    uint32_t now;
    GLOBAL_INT_DISABLE();
    now = system_get_curr_time();
    if (s_tick_ready) {
        s_ms += now >= s_time_last ? now - s_time_last :
                0x05000000u - s_time_last + now;
        s_time_last = now;
    }
    GLOBAL_INT_RESTORE();
    return s_ms;
}

/* 忙等 ms 毫秒；无返回值。ms*10 须不溢出，长延时会阻塞主循环的 BLE 调度。 */
void sdk_delay_ms(uint32_t ms)
{
    /* os_timer 由 BLE 栈调度推进；纯延时用 SDK 的忙等，避免依赖调度 */
    co_delay_100us(ms * 10u);
}

/* ============================ UART0（桥数据面） ============================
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

/* 将 rx_port/rx_pin、tx_port/tx_pin 切到 UART0 复用 0x04，RX 上拉；无返回值。
 * 端口为板级大写字母、pin 为端口内位号，须选择支持 UART0 的引脚。
 * 键盘 PA0/PA1 与 ROM 烧录口重叠，烧录时需断开对端数据连线。 */
void sdk_data_uart_mux(char rx_port, uint8_t rx_pin, char tx_port, uint8_t tx_pin)
{
    uint8_t rp = (uint8_t)(rx_port - 'A');
    uint8_t tp = (uint8_t)(tx_port - 'A');

    system_set_port_mux(rp, rx_pin, FR_MUX_UART0);
    system_set_port_mux(tp, tx_pin, FR_MUX_UART0);
    gpio_set_portpull(gpio_port(rx_port), (uint8_t)(1u << rx_pin), GPIO_PULLUP);
}

/* 以 baud（bps）初始化 UART0：96MHz 时钟、8N1、FIFO，开启 RX/线状态 IRQ；
 * 无返回值，调用前须配置引脚复用。RX FIFO 触发及接收超时均由同一 ISR 排空，
 * 短帧不足 FIFO 触发阈值时也要依靠硬件接收超时中断送入软件接收队列。 */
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

/* 将字节 b 写入 TX FIFO；成功入 FIFO 返回 true，未就绪或等待耗尽返回 false。
 * 最多轮询 200000 次 TFNF，此保护是循环次数而非毫秒超时，不能保证字节已上线路。 */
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

/* 无参数；仅 UART 就绪、TX FIFO 空且移位寄存器也空时返回 true。 */
bool sdk_data_uart_tx_empty(void)
{
    return s_data_uart_ready && (Uart0->USR.TFE == 1u) &&
           (Uart0->LSR.LSR_BIT.TEMT == 1u);
}

/* en 控制 UART0 RX 中断及 NVIC 通道；无返回值，未初始化时忽略。
 * 关闭 NVIC 通道也会屏蔽该通道的线状态 IRQ，不修改 FIFO 内已接收的数据。 */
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

/* UART0 ISR；无参数、无返回值，覆盖 boot_vectors.c 的弱中断向量。
 * 读取线状态并上报溢出/帧/校验错误；FIFO 触发与接收超时共用 RFNE 排空路径。
 * 单次最多 feed 64 字节，只推进软件接收队列、不在 IRQ 内解析协议，避免持续
 * 输入把 ISR 无限延长并饿死 BLE 调度；余下 FIFO 数据留给后续中断处理。 */
void uart0_isr(void)
{
    uint32_t lsr = Uart0->LSR.LSR_DWORD;
    uint8_t  err = 0u;
    uint8_t  guard = 64u;

    (void)Uart0->FCR_IID.IID;    /* 读 IIR 清中断 */

    if (lsr & 0x02u) { err |= BRIDGE_RX_ERR_OVERRUN; }
    if (lsr & 0x08u) { err |= BRIDGE_RX_ERR_FRAME; }
    if (lsr & 0x04u) { err |= BRIDGE_RX_ERR_PARITY; }
    if (err != 0u) {
        bridge_uart_note_rx_error(err);
    }

    while ((guard-- > 0u) && (Uart0->USR.RFNE != 0u)) {
        bridge_uart_isr_feed((uint8_t)Uart0->DATA_DLL.DATA);
    }
}

/* ============================ 调试串口（仅 TX） ============================
 * 键盘：PA5 = UART2_TXD（复用号 0x0B，见 FR201x-U 参考手册 附录 I）
 * 接收器：PA1 = UART0_TXD（复用号 0x04；PA5 已被 USB_DM 占用）
 */
static UART_HandleTypeDef s_dbg_uart;
static bool               s_dbg_uart_ready;

/* 按板级选择初始化仅 TX 的 8N1/FIFO 调试 UART，baud 单位 bps；无返回值。
 * 重复调用不重配；键盘 PA5 用 UART2，接收器 PA1 用 UART0，避开 USB PA5。 */
void sdk_dbg_uart_init(uint32_t baud)
{
    if (s_dbg_uart_ready) {
        return;
    }

    memset(&s_dbg_uart, 0, sizeof(s_dbg_uart));
#if BRIDGE_DBG_UART == 2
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

/* 同步发送 d 指向的 len 字节日志；无返回值，未就绪、空指针或零长度时忽略。
 * 厂商 uart_transmit 负责等待发送，调用会占用主循环时间，不宜输出长日志。 */
void sdk_dbg_uart_write(const uint8_t *d, uint16_t len)
{
    if (!s_dbg_uart_ready || d == 0 || len == 0u) {
        return;
    }
    uart_transmit(&s_dbg_uart, (uint8_t *)d, len);
}

/* ============================ GPIO ============================ */

/* 将大写端口字母 p 转为 SDK GPIO 枚举；B..E 对应各端口，其余返回 GPIO_A。
 * 这是板级合法端口的内部转换，不负责校验外部输入。 */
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

/* 将 port（大写端口字母）的 pin（位号）切回普通 GPIO；无返回值。
 * 仅修改复用，方向/上下拉须另外初始化；切换 UART/USB 等占用脚前须确认板级用途。 */
void sdk_gpio_mux_gpio(char port, uint8_t pin)
{
    (void)pin;
    system_set_port_mux((uint8_t)(port - 'A'), pin, PORT_FUNC_GPIO);
}

/* 将 port/pin 配为普通 GPIO 推挽输出、无上下拉，并写入 high 电平；无返回值。
 * port 为大写端口字母、pin 为板级合法位号，初始化会覆盖原有外设复用。 */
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

/* 将 port（大写端口字母）/pin（位号）配为普通 GPIO 上拉输入；无返回值。 */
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

/* 向已初始化的 port/pin 输出 high 电平；无返回值，不改复用或方向。 */
void sdk_gpio_write(char port, uint8_t pin, bool high)
{
    gpio_write_pin(gpio_port(port), (uint8_t)(1u << pin),
                   high ? GPIO_PIN_SET : GPIO_PIN_CLEAR);
}

/* 读取 port（大写端口字母）/pin（位号），高电平返回 true；不改引脚配置。 */
bool sdk_gpio_read(char port, uint8_t pin)
{
    return gpio_read_pin(gpio_port(port), (uint8_t)(1u << pin)) == GPIO_PIN_SET;
}

/* ============================ Flash ============================
 * addr 均是相对内部 Flash 基址 0x10000000 的偏移，不是 XIP 绝对地址。
 * 本层仅转发 SDK，不检查分区边界；调用方须避开程序、NV/MAC 及 BLE 持久化区。
 * 写入前须保证目标已擦除（编程只允许 1->0）；擦除按 4KB 扇区安排，覆盖范围内
 * 的其它数据须由调用方保存/重写，不可把任意字节区间当成独立可擦单元。 */

/* 从相对偏移 addr 读取 len 字节到 buf；成功返回 0，空缓冲/零长度/SDK 失败为 -1。 */
int sdk_flash_read(uint32_t addr, void *buf, uint16_t len)
{
    if (buf == 0 || len == 0u) {
        return -1;
    }
    return (flash_read(addr, len, (uint8_t *)buf) == 0u) ? 0 : -1;
}

/* 向相对偏移 addr 编程 buf 的 len 字节，不自动擦除；成功返回 0，
 * 空缓冲/零长度/SDK 失败返回 -1。页拆分遵循 SDK，调用方负责擦除及数据范围。 */
int sdk_flash_write(uint32_t addr, const void *buf, uint16_t len)
{
    if (buf == 0 || len == 0u) {
        return -1;
    }
    return (flash_write(addr, len, (uint8_t *)buf) == 0u) ? 0 : -1;
}

/* 擦除相对偏移 addr 起的 len 范围，按 SDK 扇区语义执行；成功 0，失败 -1。
 * 调用方应提供 4KB 对齐地址/整扇区长度；本层不校验对齐、不保存被擦数据。 */
int sdk_flash_erase(uint32_t addr, uint32_t len)
{
    return (flash_erase(addr, len) == 0u) ? 0 : -1;
}

/* 无参数；返回 Flash 厂商/型号识别 ID，不是芯片唯一序列号，不能保证设备唯一。 */
uint32_t sdk_flash_id(void)
{
    return flash_read_id();
}

/* ============================ 芯片信息 / 系统 ============================ */

/* 读取专用扇区 MAC 到 mac[6]；全 FF 时用固定前缀和 Flash ID 生成并尝试持久化。
 * mac 为空或读取失败返回 -1，否则返回 0；首次擦写结果未检查，不保证保存成功。
 * Flash ID 不是唯一序列号，同型号器件可能生成相同地址，量产须另行分配唯一 MAC。 */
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

        /* 用 Flash 型号 ID + 固定前缀生成候选地址，尝试写入专用扇区；不保证唯一。 */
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

/* 无参数、正常不返回；忙等约 20ms 后发出 Cortex-M 系统复位。 */
void sdk_reset(void)
{
    co_delay_100us(200);
    NVIC_SystemReset();
}

/* 无参数、无返回值；先由 boot 层写入启动请求，成功才复位，失败则保持当前运行。 */
void sdk_enter_bootloader(void)
{
    extern int fr_boot_request(void);
    if (fr_boot_request() == 0) {
        sdk_reset();
    }
}

/* 无参数、无返回值；禁止系统深睡，不停止 BLE 调度，也不关闭 USB/UART。 */
void sdk_sleep_disable(void)
{
    system_sleep_disable();
}

/* ============================ 低功耗 ============================ */
#if !BRIDGE_BOARD_IS_DONGLE
static uint32_t s_gpio_data[5];
static uint32_t s_gpio_dir[5];
static uint32_t s_gpio_mux[4];
static uint32_t s_gpio_pull_en;
static uint32_t s_gpio_pull_sel;
static struct system_iocctrl0_t s_gpio_ioc0;
static struct system_iocctrl1_t s_gpio_ioc1;
static uint32_t s_data_ier;
static uint32_t s_dbg_ier;

/* 厂商睡前回调；无参数、无返回值，必须位于 RAM，避免 Flash 停振阶段取指。
 * 保存 A..E 数据/方向、复用、上下拉、IOC 和就绪 UART 的 IER，停止 RC 校准。
 * 此处只保存 UART 中断配置；UART 完整重建在唤醒后 Flash 可用阶段完成。 */
__attribute__((section("ram_code"))) void user_entry_before_sleep_imp(void)
{
    unsigned i;
    volatile uint32_t *data = &GPIO->PortA_DATA;
    volatile uint32_t *dir = &GPIO->PortA_OutputEN;

    for (i = 0u; i < 5u; ++i) {
        s_gpio_data[i] = data[i];
        s_gpio_dir[i] = dir[i];
    }
    for (i = 0u; i < 4u; ++i) {
        s_gpio_mux[i] = system_regs->port_mux[i];
    }
    s_gpio_pull_en = system_regs->port_pull_enable;
    s_gpio_pull_sel = system_regs->port_pull_sel;
    s_gpio_ioc0 = system_regs->iocctrl0;
    s_gpio_ioc1 = system_regs->iocctrl1;
    if (s_data_uart_ready) {
        s_data_ier = Uart0->IER_DLH.DLH;
    }
    if (s_dbg_uart_ready) {
        s_dbg_ier = s_dbg_uart.UARTx->IER_DLH.DLH;
    }
    pmu_calibration_stop();
    co_delay_100us(1u);
    /* driver_pmu.c 的 PORTA/B_LAST_STATUS + XOR_EN 支持 PA0/PB3，
     * 不是只对 HDONKEY 有效的 shutdown 唤醒。保持 UART RX/nRESET 上拉。 */
    pmu_oscap_set(0);
}

/* 厂商醒后 RAM 回调；无参数、无返回值，由 schedule_backward 调用。
 * 恢复系统/GPIO 时钟、输出数据/方向、复用/上下拉/IOC，再恢复 UART 时钟和校准。
 * UART 驱动初始化及 IER 恢复留给 sleep_poll，不能在 Flash 尚不可用时调用。 */
__attribute__((section("ram_code"))) void user_entry_after_sleep_imp(void)
{
    unsigned i;
    volatile uint32_t *data = &GPIO->PortA_DATA;
    volatile uint32_t *dir = &GPIO->PortA_OutputEN;

    system_set_clock(FR_SYSTEM_CLOCK_SEL);
    __SYSTEM_GPIO_CLK_ENABLE();
    for (i = 0u; i < 5u; ++i) {
        data[i] = s_gpio_data[i];
        dir[i] = s_gpio_dir[i];
    }
    for (i = 0u; i < 4u; ++i) {
        system_regs->port_mux[i] = s_gpio_mux[i];
    }
    system_regs->port_pull_enable = s_gpio_pull_en;
    system_regs->port_pull_sel = s_gpio_pull_sel;
    system_regs->iocctrl0 = s_gpio_ioc0;
    system_regs->iocctrl1 = s_gpio_ioc1;
    if (s_data_uart_ready) {
        __SYSTEM_UART0_CLK_ENABLE();
        __SYSTEM_UART0_CLK_SELECT_96M();
        system_regs->rst.uart0_rst = 0;

    }
    if (s_dbg_uart_ready) {
#if BRIDGE_DBG_UART == 2
        __SYSTEM_UART2_CLK_ENABLE();
#else
        __SYSTEM_UART0_CLK_ENABLE();
        __SYSTEM_UART0_CLK_SELECT_96M();
        system_regs->rst.uart0_rst = 0;
#endif

    }
    pmu_calibration_start(PMU_CALI_SEL_RCLFOSC, LP_RC_CALIB_CNT);
    co_delay_100us(1u);
    NVIC_EnableIRQ(PMU_IRQn);
}
#endif

/* 轮询休眠；allowed 表示上层任务/软件 UART 均空闲且非 OTA/SRRC，无返回值。
 * 未放行/时基未就绪/射频测试中禁止深睡；额外检查硬件 TX 和 RX FIFO，临界区
 * 内避免检查后与 ISR 竞态。键盘用 BLE 栈保存/恢复深睡，接收器只做 CPU WFI。
 * PA0(RX)/PB3(nRESET) 必须先为高，PMU LAST_STATUS + XOR 检测后续电平变化。
 * PA0 唤醒边沿不是可保留的 UART 字节：对端须先 wake，待 UART 恢复再发/重发
 * 完整帧，不能把唤醒用的首字节当作正常帧头。深睡返回先执行 backward 回调，
 * 再重建 UART/IER 并恢复诊断寄存器；前后采样连续 BLE 时基以累计睡眠时间。 */
__attribute__((section("ram_code"))) void sdk_sleep_poll(bool allowed)
{
    if (!allowed || !s_tick_ready || s_test_mode != 0u) {
        system_sleep_disable();
        ble_stack_schedule_backward();
        return;
    }
#if !BRIDGE_BOARD_IS_DONGLE
    uint32_t diag_port = __jump_table.diag_port;
    uint32_t diag_reg = *(volatile uint32_t *)0x50000024;
#endif
    (void)sdk_millis();
    GLOBAL_INT_DISABLE();
    if ((s_data_uart_ready &&
         (!sdk_data_uart_tx_empty() || Uart0->USR.RFNE != 0u)) ||
        (s_dbg_uart_ready &&
         (s_dbg_uart.UARTx->USR.TFE == 0u || s_dbg_uart.UARTx->LSR.LSR_BIT.TEMT == 0u))) {
        GLOBAL_INT_RESTORE();
        return;
    }
#if BRIDGE_BOARD_IS_DONGLE
    /* USB 深睡恢复/PMU 唤醒未验证：保留 USB 时钟和寄存器，只让 CPU WFI。 */
    system_sleep_disable();
    SCB->SCR &= ~SCB_SCR_SLEEPDEEP_Msk;
    __DSB();
    __WFI();
    __ISB();
#else
    /* 防止在 RX 起始位或 nRESET 已拉低时丢掉 XOR 唤醒。 */
    if (sdk_gpio_read('A', 0u) && sdk_gpio_read('B', 3u)) {
        system_sleep_enable();
        if (ble_stack_sleep_check() == 2u) {
            /* PMU辅助函数及UART初始化在Flash可用阶段调用，不放RAM回调。 */
            pmu_port_wakeup_func_set(GPIO_PORT_A, GPIO_PIN_0);
            pmu_port_wakeup_func_set(GPIO_PORT_B, GPIO_PIN_3);
            /* 厂商 enter_sleep 内含 low_power_save/restore；勿额外 WFI。 */
            ble_stack_enter_sleep();
            /* backward才调用after回调；先恢复GPIO/时钟，再初始化UART。 */
            ble_stack_schedule_backward();
            pmu_port_wakeup_func_clear(GPIO_PORT_A, GPIO_PIN_0);
            pmu_port_wakeup_func_clear(GPIO_PORT_B, GPIO_PIN_3);
            if (s_data_uart_ready) {
                uart_init_ex(&s_data_uart);
                Uart0->IER_DLH.DLH = s_data_ier;
            }
            if (s_dbg_uart_ready) {
                uart_init_ex(&s_dbg_uart);
                s_dbg_uart.UARTx->IER_DLH.DLH = s_dbg_ier;
            }
            __jump_table.diag_port = diag_port;
            *(volatile uint32_t *)0x50000024 = diag_reg;
        }
    }
#endif
    GLOBAL_INT_RESTORE();
    ble_stack_schedule_backward();
    (void)sdk_millis();
}

/* ============================ 射频增强 ============================
 * FR800x-U SDK v2.2 的 patch_rf.o 提供 double rate 相关接口；启用后
 * 最小连接间隔可低于 BLE 默认的 7.5ms（键盘低延迟链路用）。
 * 实际链接库已导出 double_rate_init/enable、disenable_conn_param_check 及
 * set_start_freq_step；弱声明仍保留以兼容缺少这些入口的库。
 * 注意：evt_time_min_slot_enable 所在的 patch.o 依赖未导出的
 * lld_con_evt_time_update_patch，虽有入口也不可调用，否则链接失败。
 */
extern void double_rate_init(void) __attribute__((weak));
extern void double_rate_enable(void) __attribute__((weak));
extern void disenable_conn_param_check(void) __attribute__((weak));
extern void set_start_freq_step(float start_freq, float step) __attribute__((weak));

static bool s_fast_response;

/* 无参数；须在 BLE patch_init 后调用，尝试启用厂商低延迟扩展。
 * double_rate_enable 为必要弱符号，缺失返回 false；其它三个入口存在才调用。
 * 成功执行 enable 返回 true 并记状态，不代表已建立 1.25ms 连接或对端支持扩展。 */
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

/* 无参数；返回本次运行是否已成功调用快速响应 enable，不探测当前链路协商结果。 */
bool sdk_rf_fast_response_supported(void)
{
    return s_fast_response;
}

/* SDK v2.2 libfr800x_stack.a 的 rf_tx_test_without_payload_continuous
 * ABI：r0=DTM信道、r1=6位RF增益、r2=PHY（1=1M）；返回值尾调lld_test_start。
 * 与厂商《FR800x系列认证测试方法V1.0.4》AT#TB单载波continue一致。
 * 库头遗漏声明；不用猜测的 dtm_* 或 HCI 注入接口。 */
extern uint8_t rf_tx_test_without_payload_continuous(uint8_t channel,
                                                    uint8_t rf_gain, uint8_t phy);
extern void rf_tx_test_stop(void);

/* SRRC：mode=0 退出（忽略 channel/power），mode=1 BLE 单载波连续发射。
 * channel 为 DTM 0..39（2402+2*channel MHz），power 档 0..3 对应 0/3/4/6dBm。
 * 返回 BRIDGE_OK；其它 mode 为 UNSUPPORTED，非法信道/功率为 PARAM，启动失败为 IO。
 * 上层须先停止广告/扫描/连接，退出后负责恢复 BLE 业务；测试期间禁止深睡。
 * 重入 mode=1 先停旧测试；启动前保存诊断、调制、RF 增益、数字/模拟 PA 寄存器，
 * 停止或启动失败均恢复，随后 backward 推进栈恢复，不让测试功率污染普通链路。 */
int sdk_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power)
{
    static const enum rf_tx_power_t levels[4] = {
        RF_TX_POWER_0dBm, RF_TX_POWER_POS_3dBm,
        RF_TX_POWER_POS_4dBm, RF_TX_POWER_POS_6dBm
    };
    uint8_t status;
    uint8_t gain;

    if (mode != 0u && mode != 1u) {
        return BRIDGE_ERR_UNSUPPORTED;
    }
    if (mode != 0u && (channel > 39u || power > 3u)) {
        return BRIDGE_ERR_PARAM;
    }
    if (s_test_mode != 0u) {
        rf_tx_test_stop();
        *(volatile uint32_t *)0x400000d0 = s_test_diag;
        *(volatile uint8_t *)0x50024139 = s_test_modulation;
        *(volatile uint8_t *)0x50024074 = s_test_rf_gain;
        *(volatile uint8_t *)0x5002403d = s_test_pa_rf;
        frspim_wr(0u, 0x1cu, 1u, s_test_analog_pa);
        s_test_mode = 0u;
        ble_stack_schedule_backward();
    }
    if (mode == 0u) {
        return BRIDGE_OK;
    }
    system_sleep_disable();
    /* 沿用core/CH58x的0/3/4/6dBm档。system_set_tx_power先完成芯片校准
     * 与PA配置，再读它写入的0x50024074低6位作为测试函数的原始增益。 */
    s_test_diag = *(volatile uint32_t *)0x400000d0;
    s_test_modulation = *(volatile uint8_t *)0x50024139;
    s_test_rf_gain = *(volatile uint8_t *)0x50024074;
    s_test_pa_rf = *(volatile uint8_t *)0x5002403d;
    s_test_analog_pa = (uint8_t)frspim_rd(0u, 0x1cu, 1u);
    system_set_tx_power(levels[power]);
    gain = *(volatile uint8_t *)0x50024074 & 0x3fu;
    status = rf_tx_test_without_payload_continuous(channel, gain, 1u);
    if (status != 0u) {
        rf_tx_test_stop();
        *(volatile uint32_t *)0x400000d0 = s_test_diag;
        *(volatile uint8_t *)0x50024139 = s_test_modulation;
        *(volatile uint8_t *)0x50024074 = s_test_rf_gain;
        *(volatile uint8_t *)0x5002403d = s_test_pa_rf;
        frspim_wr(0u, 0x1cu, 1u, s_test_analog_pa);
        ble_stack_schedule_backward();
        return BRIDGE_ERR_IO;
    }
    s_test_mode = 1u;
    return BRIDGE_OK;
}

/* 无参数、无返回值；设置普通链路的端口约定功率 4dBm。
 * 名称 max 是接口历史命名，不是芯片最大 6dBm；SRRC 的 6dBm 档另行配置。 */
void sdk_rf_set_tx_power_max(void)
{
    /* 使用库导出的 system_set_tx_power 完成校准和 PA 配置。 */
    system_set_tx_power(RF_TX_POWER_POS_4dBm);
}
