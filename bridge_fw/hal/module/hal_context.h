/**
  ******************************************************************************
  * @file    hal_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧模组的硬件抽象层（HAL）接口定义。
  *          各外设以「操作表 + 上下文」的形式暴露，上层只依赖本头文件，
  *          平台差异由 port 层的实现消化。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef HAL_CONTEXT_H
#define HAL_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "pin_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 回调类型 ------------------------------ */

/**
  * @brief  串口逐字节接收回调，在接收中断上下文中被调用
  * @param  ctx:  注册时传入的上下文指针
  * @param  byte: 本次收到的字节
  */
typedef void (*hal_uart_rx_cb_t)(void *ctx, uint8_t byte);

/**
  * @brief  串口发送完成回调，在一帧数据全部送出后被调用
  * @param  ctx: 注册时传入的上下文指针
  */
typedef void (*hal_uart_tx_done_cb_t)(void *ctx);

/* ------------------------------ UART ------------------------------ */

/**
  * @brief  UART 驱动操作表，由具体平台实现，供协议 UART 层调用。
  */
typedef struct {
    bool (*init)(uint32_t baudrate);                        /*!< 按给定波特率初始化串口 */
    bool (*start_receive)(void);                            /*!< 打开接收（一般挂接收中断） */
    uint16_t (*send)(const uint8_t *data, uint16_t length); /*!< 启动一次发送，返回实际受理的字节数 */
    bool (*is_send_busy)(void);                             /*!< 查询发送是否仍在进行 */
    void (*register_rx_cb)(hal_uart_rx_cb_t cb, void *ctx); /*!< 注册接收回调及其上下文 */
    void (*register_tx_done_cb)(hal_uart_tx_done_cb_t cb, void *ctx); /*!< 注册发送完成回调 */
} hal_uart_ops_t;

/* ------------------------------ ADC ------------------------------ */

/**
  * @brief  ADC 驱动操作表，用于电池电压采样。
  */
typedef struct {
    bool (*init)(void);                        /*!< 初始化 ADC 采样通道 */
    bool (*read_raw)(uint16_t *out_raw);       /*!< 读取一次原始采样值 */
    void (*stop)(void);                        /*!< 停止采样并释放 ADC 通道 */
    bool (*read_calibrated_mv)(uint16_t *out_mv); /*!< 读取已换算为 mV 的采样结果 */
} hal_adc_ops_t;

/* ------------------------------ GPIO ------------------------------ */

/**
  * @brief  GPIO 驱动操作表。
  */
typedef struct {
    bool (*init)(void);                                     /*!< 初始化 GPIO 驱动 */
        /*
     * 板级配置访问。`apply` 对单个脚按固定顺序完成整套动作：
     * 功能复用 → 归属域 → 上下拉 → 方向 → 初始电平。顺序不能乱 ——
     * 后面的步骤只有在脚已经交给正确的域之后才会生效。
     * `read`/`write` 接收 pin_id，在内部解析是 CPU 域还是 PMU 域，
     * 所以调用方永远不必知道某个脚属于哪一侧。
     * 这里刻意不提供 (port, bit) 形式的变体：那种写法只能正确读 PMU 域的脚，
     * 对其它脚会变成一个悄悄给出错误答案的陷阱。
     */
    bool (*apply)(const pin_setup_t *setup);                /*!< 按 pin_setup_t 描述配置单个引脚 */
    bool (*read)(uint8_t pin_id);                           /*!< 读取引脚电平，pin_id = port * 8 + bit */
    bool (*write)(uint8_t pin_id, uint8_t level);           /*!< 输出指定电平，非 0 为高 */
} hal_gpio_ops_t;

/* ------------------------------ 射频测试 ------------------------------ */

/**
  * @brief  射频测试操作表，用于产测时的单载波发射。
  */
typedef struct {
    bool (*start_cw)(uint8_t channel, int8_t power_dbm);    /*!< 在指定信道以指定功率发射单载波 */
    void (*stop)(void);                                     /*!< 停止单载波发射 */
} hal_rf_test_ops_t;

/* ------------------------------ Flash ------------------------------ */

/**
  * @brief  Flash 读写擦操作表，供持久化模块使用。
  */
typedef struct {
    bool (*read)(uint32_t address, uint8_t *buffer, uint16_t length);        /*!< 从指定地址读出一段数据 */
    bool (*write)(uint32_t address, const uint8_t *buffer, uint16_t length); /*!< 向指定地址写入一段数据 */
    bool (*erase)(uint32_t address, uint32_t length);                        /*!< 擦除起始地址所在的整段区域 */
} hal_flash_ops_t;

/* ------------------------------ 看门狗 ------------------------------ */

/**
  * @brief  看门狗操作表。
  */
typedef struct {
    bool (*init)(void);                                     /*!< 初始化看门狗 */
    void (*feed)(void);                                     /*!< 喂狗 */
    void (*enable)(void);                                   /*!< 使能看门狗计数 */
    void (*disable)(void);                                  /*!< 关闭看门狗计数 */
} hal_wdt_ops_t;

/* ------------------------------ 低功耗 ------------------------------ */

/**
  * @brief  低功耗控制操作表，用于告知 PMU 当前能否进入睡眠。
  */
typedef struct {
    void (*feed_enter)(void);                               /*!< 进入临界区：禁止 PMU 睡眠并喂狗 */
    void (*feed_exit)(void);                                /*!< 退出临界区：恢复 PMU 睡眠能力 */
    void (*disable_sleep)(void);                            /*!< 禁止芯片进入睡眠 */
    void (*enable_sleep)(void);                             /*!< 允许芯片进入睡眠 */
    void (*sleep_if_idle)(void);                            /*!< 空闲时立即尝试进入睡眠 */
} hal_power_ops_t;

/* ------------------------------ 系统 ------------------------------ */

/**
  * @brief  系统级操作表：唯一 ID、软复位与系统节拍。
  */
typedef struct {
    void (*get_unique_id)(uint8_t out[6]);                  /*!< 读取 6 字节芯片唯一 ID */
    void (*reset)(uint32_t reason);                         /*!< 以指定原因发起软复位 */
    uint32_t (*get_tick_ms)(void);                          /*!< 读取系统毫秒节拍 */
} hal_system_ops_t;

/**
  * @brief  HAL 上下文：把各外设操作表聚合成一组指针。
  * @note   成员均为指向静态常量表的指针，由 platform_hal_init() 一次性绑定。
  */
typedef struct {
    const hal_uart_ops_t *uart;                             /*!< 串口操作表（协议 UART） */
    const hal_gpio_ops_t *gpio;                             /*!< GPIO 操作表 */
    const hal_adc_ops_t *adc;                               /*!< ADC 操作表（电池电压采样） */
    const hal_rf_test_ops_t *rf_test;                       /*!< 射频测试操作表 */
    const hal_flash_ops_t *flash;                           /*!< Flash 操作表（持久化） */
    const hal_wdt_ops_t *wdt;                               /*!< 看门狗操作表 */
    const hal_power_ops_t *power;                           /*!< 低功耗控制操作表 */
    const hal_system_ops_t *system;                         /*!< 系统操作表（ID／复位／节拍） */
} hal_context_t;

/*
 * 发送完成轮询，由组装根的 main 循环驱动。
 * 接收走中断，不需要任何轮询入口。
 */
void hal_uart_poll_tx_complete(void);

/* 绑定具体的 HAL 函数表（实现在 src/hal/hal_context.c）。 */
void platform_hal_init(hal_context_t *hal);

#ifdef __cplusplus
}
#endif

#endif
