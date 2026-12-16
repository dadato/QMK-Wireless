/* FR2012A SDK 系统/外设原语边界
 *
 * 与 port/ch58x 同构：这些原语不向上层暴露厂商类型，可由 test_host/sdk_stub.c 顶替。
 * SDK 头不只用于对应 .c，芯片的 BLE/GATT/HID/USB 与 boot 适配也直接使用 SDK。
 */
#ifndef BRIDGE_FR2012A_SDK_H
#define BRIDGE_FR2012A_SDK_H

#include <stdint.h>
#include <stdbool.h>

/* ---------------- 系统 / 时间 ---------------- */
/* 无参数、无返回值；初始化 PMU/系统/GPIO 时钟、QSPI 四线读与 RC 校准，先禁止深睡。
 * 默认系统时钟选择 5=96MHz，QSPI 选 128MHz 参考源及内部 Flash 分频值 0。 */
void     sdk_sys_init(void);
/* 无参数、无返回值；BLE 栈初始化后建立连续毫秒时基，重复调用不清零，
 * 不创建周期唤醒 timer；睡眠时间由协议栈恢复补偿。 */
void     sdk_tick_init(void);
/* 无参数；返回累计毫秒（uint32_t 自然回绕），未初始化为当前累计值（初始 0）。
 * 原始时基按 0x05000000 回绕，采样间隔须小于一个原始周期。 */
uint32_t sdk_millis(void);
/* 忙等 ms 毫秒，无返回值；ms*10 须不溢出，长延时会阻塞 BLE 主循环调度。 */
void     sdk_delay_ms(uint32_t ms);

/* ---------------- UART0：桥数据面 ---------------- */
/* baud 单位 bps；初始化 96MHz 时钟、8N1/FIFO 与 RX/线状态 IRQ，无返回值。
 * 调用前配置复用；ISR 处理 FIFO 及接收超时，每次最多 feed 64 字节，不解析协议。 */
void     sdk_data_uart_init(uint32_t baud);
/* 将 b 写入 TX FIFO；最多轮询 200000 次非满状态，成功入 FIFO 返回 true，
 * 超时/未就绪返回 false；这不是毫秒超时，也不表示字节已经发送完毕。 */
bool     sdk_data_uart_write_byte(uint8_t b);
/* 无参数；UART 就绪且 TX FIFO/移位寄存器均空时返回 true。 */
bool     sdk_data_uart_tx_empty(void);
/* en 控制 RX 中断及整个 UART0 NVIC 通道，无返回值；未初始化时忽略。 */
void     sdk_data_uart_irq_enable(bool en);

/* ---------------- 调试串口：printf 日志（仅 TX） ----------------
 * 键盘 = UART2(PA5)，接收器 = UART0(PA1)，由板级 BRIDGE_DBG_UART 选择。 */
/* baud 单位 bps，配置仅 TX 的 8N1/FIFO；无返回值，重复调用不重配。 */
void     sdk_dbg_uart_init(uint32_t baud);
/* 同步发送 d 的 len 字节，无返回值；未就绪、d 为空或 len=0 时忽略。 */
void     sdk_dbg_uart_write(const uint8_t *d, uint16_t len);

/* ---------------- GPIO ----------------
 * port 为大写端口字母、pin 为端口内合法位号，由板级配置保证有效性。 */
/* 将 port/pin 切为 GPIO 推挽输出、无上下拉，写入 high 电平；无返回值。 */
void     sdk_gpio_out_init(char port, uint8_t pin, bool high);
/* 将 port/pin 切为 GPIO 上拉输入；无返回值，会覆盖外设复用。 */
void     sdk_gpio_in_pullup(char port, uint8_t pin);
/* 向已初始化的 port/pin 写 high 电平；无返回值，不修改复用/方向。 */
void     sdk_gpio_write(char port, uint8_t pin, bool high);
/* 读取 port/pin；高电平返回 true，不修改配置。 */
bool     sdk_gpio_read(char port, uint8_t pin);
/* 将 rx_port/rx_pin、tx_port/tx_pin 映射为 UART0 复用 0x04，RX 上拉；无返回值。
 * 须选支持此功能的脚；键盘 PA0/PA1 也是 ROM 烧录口，烧录时需断开对端。 */
void     sdk_data_uart_mux(char rx_port, uint8_t rx_pin,
                           char tx_port, uint8_t tx_pin);
/* 将 port/pin 切回普通 GPIO；无返回值，仅改复用，不设置方向/上下拉。 */
void     sdk_gpio_mux_gpio(char port, uint8_t pin);

/* ---------------- Flash（内部 512KB） ----------------
 * addr 是相对 Flash 基址 0x10000000 的偏移，不能传 XIP 绝对地址。
 * 调用方负责分区边界、避开程序/NV/MAC/BLE 区，以及擦除范围内数据的保存/重写。 */
/* 从 addr 读取 len 字节到 buf；成功 0，空缓冲/零长度/SDK 失败为 -1。 */
int      sdk_flash_read(uint32_t addr, void *buf, uint16_t len);
/* 向 addr 写 buf 的 len 字节；成功 0，空缓冲/零长度/SDK 失败为 -1。
 * 不自动擦除，只允许 1->0 编程；页拆分遵循 SDK，调用方先保证目标已擦除。 */
int      sdk_flash_write(uint32_t addr, const void *buf, uint16_t len);
/* 擦除 addr 起 len 范围；成功 0、失败 -1。应提供 4KB 对齐地址与整扇区长度，
 * 本层不校验对齐，不支持任意字节独立擦除，也不保留被擦范围内其它数据。 */
int      sdk_flash_erase(uint32_t addr, uint32_t len);
/* 无参数；返回 Flash 厂商/型号 ID，不是唯一序列号，不能保证设备唯一。 */
uint32_t sdk_flash_id(void);

/* ---------------- 芯片信息 / 系统控制 ---------------- */
/* 将专用扇区 MAC 读到 mac[6]；空指针/读取失败返回 -1，其余返回 0。
 * 全 FF 时以固定前缀和 Flash ID 生成并尝试保存，擦写结果未检查；
 * Flash ID 不保证唯一，可能出现相同 MAC，量产应另行分配唯一地址。 */
int      sdk_mac_get(uint8_t mac[6]);
/* 无参数；约 20ms 忙等后请求系统复位，正常不返回。 */
void     sdk_reset(void);
/* 无参数、无返回值；boot 层请求成功后复位进入引导流程，失败则继续运行。 */
void     sdk_enter_bootloader(void);

/* ---------------- 低功耗 ---------------- */
/* 无参数、无返回值；禁止深睡，不停止 BLE 调度或关闭 USB/UART。 */
void     sdk_sleep_disable(void);
/* allowed 必须同时满足：core 已请求休眠、软件 UART TX/RX 及待处理任务空、
 * 非 OTA、非 SRRC；无返回值。SDK 额外检查硬件 UART，未建时基时不放行。
 * 键盘 RAM 回调保存/恢复 GPIO、复用/上下拉/IOC 与时钟；醒后 backward 回调
 * 完成恢复，再在 Flash 可用阶段重建 UART 并恢复 IER/诊断寄存器。
 * PA0(RX)/PB3(nRESET) 高电平采样后使用 PMU LAST_STATUS/XOR 电平变化唤醒；
 * 唤醒不保留 UART 首字节，发送端必须先 wake、等待恢复，再发/重发完整帧。
 * 接收器只执行 CPU WFI，清除 SLEEPDEEP，不关闭 USB 时钟或丢弃 USB 寄存器。 */
void     sdk_sleep_poll(bool allowed);

/* core 契约：mode=0 退出（忽略 channel/power）、mode=1 BLE SRRC 单载波连续发射，
 * 不是通用 TX/RX/CW 模式。channel 为 DTM 0..39（2402+2*channel MHz），
 * power 为 core 档 0..3，对应 0/3/4/6dBm；成功返回 BRIDGE_OK，
 * 其它 mode 为 UNSUPPORTED，非法信道/功率为 PARAM，启动失败为 IO。
 * port 须先停止 BLE 广告/扫描/连接，退出后恢复业务；重入先停止旧测试。
 * SDK 保存诊断/调制/RF 增益/数字与模拟 PA 寄存器，退出或失败时恢复，测试禁深睡。 */
int      sdk_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power);

/* ---------------- 射频增强（厂商扩展接口） ----------------
 * 实际 libfr800x_stack.a 已导出 double_rate_init/enable、disenable_conn_param_check
 * 和 set_start_freq_step；保留弱符号接入以兼容缺少扩展的库。
 * evt_time_min_slot_enable 内部依赖未导出的 lld_con_evt_time_update_patch，
 * 即使存在入口也不可调用，否则链接失败。 */
/* 无参数；patch_init 后调用，double_rate_enable 缺失返回 false，存在则启用并
 * 返回 true；其它扩展入口存在才调用。启用可支持 1.25ms 下限，不保证链路已协商。 */
bool     sdk_rf_fast_response_enable(void);
/* 无参数；返回本次运行是否成功调用 enable，而非探测当前连接间隔/对端支持。 */
bool     sdk_rf_fast_response_supported(void);

/* 无参数、无返回值；用 system_set_tx_power 设置普通链路约定功率 4dBm。
 * max 是历史接口名，不是芯片最大 6dBm；SRRC 的 6dBm 档独立配置。 */
void     sdk_rf_set_tx_power_max(void);

#endif /* BRIDGE_FR2012A_SDK_H */
