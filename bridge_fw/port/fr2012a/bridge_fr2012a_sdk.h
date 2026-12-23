/**
  ******************************************************************************
  * @file    bridge_fr2012a_sdk.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A SDK 原语边界（平台唯一接触点）：系统时间、UART、GPIO、Flash、
  *          芯片信息、看门狗与射频增强接口的声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 与 port/ch58x 同构：port 层逻辑只依赖本头文件，SDK 头仅在本文件的 .c 中出现，
 * 因此 port 逻辑可被 test_host/sdk_stub.c 顶替后验证。 */
#ifndef BRIDGE_FR2012A_SDK_H
#define BRIDGE_FR2012A_SDK_H

#include <stdint.h>
#include <stdbool.h>

/* ------------------------------ 系统 / 时间 ------------------------------ */

/**
  * @brief  系统级初始化：时钟、Flash 读加速与 GPIO 时钟（关闭 MCU 休眠）。
  */
void     sdk_sys_init(void);
/* 1ms 时基（os_timer）：协议栈初始化之后调用 */
/**
  * @brief  启动 1ms 硬件时基（Timer0），供 sdk_millis() 使用。
  */
void     sdk_tick_init(void);
/**
  * @brief  读取上电以来的毫秒计数。
  */
uint32_t sdk_millis(void);
/**
  * @brief  忙等延时指定毫秒数。
  */
void     sdk_delay_ms(uint32_t ms);

/* ------------------------------ UART0：桥数据面 ------------------------------ */

/**
  * @brief  初始化 UART0 桥数据面（8N1、FIFO、96MHz 时钟源）。
  */
void     sdk_data_uart_init(uint32_t baud);
/* 写一个字节（等待 TX FIFO 非满）；返回 false 表示超时/未就绪 */
/**
  * @brief  向 UART0 写入一个字节。
  * @retval true 表示发送成功，false 表示未就绪或等待超时
  */
bool     sdk_data_uart_write_byte(uint8_t b);
/**
  * @brief  查询 UART0 发送 FIFO 是否已排空。
  */
bool     sdk_data_uart_tx_empty(void);
/**
  * @brief  开关 UART0 接收中断（含 NVIC 通道）。
  */
void     sdk_data_uart_irq_enable(bool en);

/* ------------------------------ 调试串口：printf 日志 ------------------------------
 * 模组与接收器统一使用 UART2：PA4(RX)、PA5(TX)。 */

/**
  * @brief  初始化调试串口（UART2 或 UART0 仅 TX，按板级宏选择），8N1。
  * @param  baud: 波特率
  */
void     sdk_dbg_uart_init(uint32_t baud);
/**
  * @brief  通过调试串口阻塞输出一段数据。
  * @param  d: 数据指针
  * @param  len: 数据长度（字节）
  */
void     sdk_dbg_uart_write(const uint8_t *d, uint16_t len);

/* ------------------------------ GPIO ------------------------------ */

/**
  * @brief  把引脚配置为推挽输出并设置初始电平。
  * @param  port: 端口字母（'A'~'E'）
  * @param  pin: 引脚号
  * @param  high: true 输出高电平，false 输出低电平
  */
void     sdk_gpio_out_init(char port, uint8_t pin, bool high);
/**
  * @brief  把引脚配置为上拉输入（按键检测用）。
  * @param  port: 端口字母（'A'~'E'）
  * @param  pin: 引脚号
  */
void     sdk_gpio_in_pullup(char port, uint8_t pin);

/**
  * @brief  设置 GPIO 引脚输出电平。
  * @param  port: 端口字母（'A'~'E'）
  * @param  pin: 引脚号
  * @param  high: true 输出高电平，false 输出低电平
  */
void     sdk_gpio_write(char port, uint8_t pin, bool high);
/**
  * @brief  读取 GPIO 引脚输入电平。
  * @param  port: 端口字母（'A'~'E'）
  * @param  pin: 引脚号
  * @retval true 表示当前为高电平
  */
bool     sdk_gpio_read(char port, uint8_t pin);
/* 把 UART0 的 RX/TX 引脚印到给定端口/引脚（板级头指定） */
/**
  * @brief  把 UART0 的 RX/TX 复用号映射到板级指定引脚，并给 RX 加上拉。
  * @param  rx_port: RX 所在端口字母（'A'~'E'）
  * @param  rx_pin: RX 引脚号
  * @param  tx_port: TX 所在端口字母（'A'~'E'）
  * @param  tx_pin: TX 引脚号
  */
void     sdk_data_uart_mux(char rx_port, uint8_t rx_pin,
                           char tx_port, uint8_t tx_pin);
/**
  * @brief  把引脚复用为普通 GPIO 功能。
  */
void     sdk_gpio_mux_gpio(char port, uint8_t pin);

/* ------------------------------ Flash（内部 512KB） ------------------------------ */

/**
  * @brief  从内部 Flash 读取一段数据。
  * @param  addr: 起始地址
  * @param  buf: 接收缓冲
  * @param  len: 读取长度（字节）
  * @retval 0 表示成功，-1 表示参数非法或读取失败
  */
int      sdk_flash_read(uint32_t addr, void *buf, uint16_t len);
/**
  * @brief  向内部 Flash 写入一段数据（目标区域须已擦除）。
  * @param  addr: 起始地址
  * @param  buf: 数据源
  * @param  len: 写入长度（字节）
  * @retval 0 表示成功，-1 表示参数非法或写入失败
  */
int      sdk_flash_write(uint32_t addr, const void *buf, uint16_t len);
/**
  * @brief  擦除内部 Flash 的一段区域（按扇区对齐）。
  * @param  addr: 起始地址
  * @param  len: 擦除长度（字节）
  * @retval 0 表示成功，-1 表示擦除失败
  */
int      sdk_flash_erase(uint32_t addr, uint32_t len);
/**
  * @brief  读取内部 Flash 芯片 ID。
  * @retval Flash ID
  */
uint32_t sdk_flash_id(void);

/* ------------------------------ 芯片信息 / 系统控制 ------------------------------ */

/**
  * @brief  获取本机 6 字节 MAC（缺失时用 Flash ID 生成并固化到专用扇区）。
  * @param  mac: 输出缓冲，至少 6 字节
  * @retval 0 表示成功，-1 表示参数非法或读取失败
  */
int      sdk_mac_get(uint8_t mac[6]);
/**
  * @brief  短延时后执行系统复位。
  */
void     sdk_reset(void);
/**
  * @brief  请求进入升级模式（当前实现等价于系统复位）。
  */
void     sdk_enter_bootloader(void);

/* ------------------------------ 看门狗（接收器 APP） ------------------------------
 * 5 秒独立看门狗（32 kHz × 32000 × 5），到期直接复位；主循环每轮喂狗。 */
/**
  * @brief  启动 5 秒独立看门狗（首次调用完成初始化，之后仅重新使能）。
  */
void     sdk_wdt_enable(void);
/**
  * @brief  喂狗（刷新看门狗计数）。
  */
void     sdk_wdt_feed(void);

/* ------------------------------ 低功耗（v1 保持常醒） ------------------------------ */

/**
  * @brief  关闭 MCU 休眠，保持系统常醒。
  */
void     sdk_sleep_disable(void);

/* ------------------------------ 射频增强（厂商完整 SDK 才具备的接口） ------------------------------
 * 依据 FR800x-U_SDK_Guide.pdf §9「保证快速响应对应接口」：
 *   disenable_conn_param_check() + evt_time_min_slot_enable(true) + double rate
 *   可把最小连接间隔从 7.5ms 压到 1.25ms。
 * 本包随附的 libfr800x_stack.a 未导出这些符号，故全部按**弱符号**接入：
 *   存在 → 自动启用并返回 true；不存在 → 跳过并返回 false（回落到 7.5ms）。
 * 换用导出这些接口的完整 SDK 库后无需改代码即生效。 */
/**
  * @brief  尝试启用厂商快速响应接口（double rate 等），确保连接间隔可低于 7.5ms。
  * @retval true 表示已启用（1.25ms 下限），false 表示本包 SDK 未导出相关符号
  * @note   必须在 patch_init() 之后调用。
  */
bool     sdk_rf_fast_response_enable(void);
/**
  * @brief  查询快速响应是否已启用。
  * @retval true 表示当前处于快速响应模式
  */
bool     sdk_rf_fast_response_supported(void);

/* 按 SDK Guide §4 设置发射功率（本库导出 system_set_tx_power） */
/**
  * @brief  把射频发射功率设为最大档（+4dBm）。
  */
void     sdk_rf_set_tx_power_max(void);

#endif /* BRIDGE_FR2012A_SDK_H */
