#ifndef HAL_CONTEXT_H
#define HAL_CONTEXT_H

#include <stdbool.h>
#include <stdint.h>

#include "pin_map.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*hal_uart_rx_cb_t)(void *ctx, uint8_t byte);
typedef void (*hal_uart_tx_done_cb_t)(void *ctx);

typedef struct {
    bool (*init)(uint32_t baudrate);
    bool (*start_receive)(void);
    uint16_t (*send)(const uint8_t *data, uint16_t length);
    bool (*is_send_busy)(void);
    void (*register_rx_cb)(hal_uart_rx_cb_t cb, void *ctx);
    void (*register_tx_done_cb)(hal_uart_tx_done_cb_t cb, void *ctx);
} hal_uart_ops_t;

typedef struct {
    bool (*init)(void);
    bool (*read_raw)(uint16_t *out_raw);
    void (*stop)(void);
    bool (*read_calibrated_mv)(uint16_t *out_mv);
} hal_adc_ops_t;

typedef struct {
    bool (*init)(void);
        /*
     * 板级配置访问。`apply` 对单个脚按固定顺序完成整套动作：
     * 功能复用 → 归属域 → 上下拉 → 方向 → 初始电平。顺序不能乱 ——
     * 后面的步骤只有在脚已经交给正确的域之后才会生效。
     * `read`/`write` 接收 pin_id，在内部解析是 CPU 域还是 PMU 域，
     * 所以调用方永远不必知道某个脚属于哪一侧。
     * 这里刻意不提供 (port, bit) 形式的变体：那种写法只能正确读 PMU 域的脚，
     * 对其它脚会变成一个悄悄给出错误答案的陷阱。
     */
    bool (*apply)(const pin_setup_t *setup);
    bool (*read)(uint8_t pin_id);
    bool (*write)(uint8_t pin_id, uint8_t level);
} hal_gpio_ops_t;

typedef struct {
    bool (*start_cw)(uint8_t channel, int8_t power_dbm);
    void (*stop)(void);
} hal_rf_test_ops_t;

typedef struct {
    bool (*read)(uint32_t address, uint8_t *buffer, uint16_t length);
    bool (*write)(uint32_t address, const uint8_t *buffer, uint16_t length);
    bool (*erase)(uint32_t address, uint32_t length);
} hal_flash_ops_t;

typedef struct {
    bool (*init)(void);
    void (*feed)(void);
    void (*enable)(void);
    void (*disable)(void);
} hal_wdt_ops_t;

typedef struct {
    void (*feed_enter)(void);
    void (*feed_exit)(void);
    void (*disable_sleep)(void);
    void (*enable_sleep)(void);
    void (*sleep_if_idle)(void);
} hal_power_ops_t;

typedef struct {
    void (*get_unique_id)(uint8_t out[6]);
    void (*reset)(uint32_t reason);
    uint32_t (*get_tick_ms)(void);
} hal_system_ops_t;

typedef struct {
    const hal_uart_ops_t *uart;
    const hal_gpio_ops_t *gpio;
    const hal_adc_ops_t *adc;
    const hal_rf_test_ops_t *rf_test;
    const hal_flash_ops_t *flash;
    const hal_wdt_ops_t *wdt;
    const hal_power_ops_t *power;
    const hal_system_ops_t *system;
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
