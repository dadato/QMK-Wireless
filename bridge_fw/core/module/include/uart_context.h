#ifndef UART_CONTEXT_H
#define UART_CONTEXT_H

#include "common_types.h"
#include "hal_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

#define UART_LINK_TX_QUEUE_DEPTH 8u
#define UART_LINK_RAW_QUEUE_DEPTH 8u
/*
 * 必须是 2 的幂，并且要明显大于 PROTOCOL_V2_MAX_FRAME_SIZE：
 * 接收是中断驱动的，主循环被 BLE 协议栈占住时靠这个环吸收字节。
 */
#define UART_LINK_RX_RING_SIZE   256u
#define UART_LINK_RX_TIMEOUT_MS  20u
#define UART_LINK_ACK_TIMEOUT_MS 120u
#define UART_LINK_ACK_RETRY_MAX  2u

typedef enum {
    UART_LINK_TX_PRIORITY_ACK = 0,
    UART_LINK_TX_PRIORITY_EVENT,
    UART_LINK_TX_PRIORITY_COMMAND,
    UART_LINK_TX_PRIORITY_HID,
    UART_LINK_TX_PRIORITY_STATUS,
} uart_link_tx_priority_t;

typedef struct {
    protocol_v2_frame_t frame;
    uart_link_tx_priority_t priority;
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];
    uint16_t raw_len;
    uint8_t retry_count;
    uint32_t last_sent_ms;
    uint32_t enqueue_order;
    bool is_ack_required;
    bool is_pending_ack;
    bool is_in_use;
    bool is_reserved; /* 业务回调期间预留 ACK，禁止提前发送。 */
} uart_link_tx_slot_t;

typedef struct {
    const hal_context_t *hal;
    app_event_cb_t event_cb;
    void *event_owner_ctx;
    protocol_v2_decoder_t decoder;
    uint8_t rx_ring[UART_LINK_RX_RING_SIZE];
    uint8_t rx_gap_before[UART_LINK_RX_RING_SIZE];
    volatile uint8_t rx_head;
    volatile uint8_t rx_tail;
    uart_link_tx_slot_t tx_queue[UART_LINK_TX_QUEUE_DEPTH];
    uint8_t raw_queue[UART_LINK_RAW_QUEUE_DEPTH][PROTOCOL_V2_RAW_SIZE];
    uint8_t raw_head;
    uint8_t raw_count;
    uint32_t num_raw_overflow;
    uint8_t seq;
    int8_t active_tx_index;
    protocol_v2_frame_t event_payload;
    /* 严格停等：仅保存最后一次成功受理的完整帧，不按时间失效。 */
    protocol_v2_frame_t last_accepted_frame;
    bool last_accepted_valid;
    uint32_t tx_order;
    volatile uint32_t last_rx_byte_ms;
    volatile bool tx_complete_pending;
    uint32_t num_rx_bytes;
    uint32_t num_rx_frames;
    uint32_t num_rx_errors;
    uint32_t num_tx_dropped;
    bool is_receiving;
        /*
     * 接收中断丢弃过字节时置位；主循环据此复位解码器，
     * 避免一个被截断的帧把紧随其后的帧一起毒掉。
     */
    volatile bool rx_overflow;
} uart_link_context_t;

void uart_link_context_init(uart_link_context_t *ctx,
                            const hal_context_t *hal,
                            app_event_cb_t event_cb,
                            void *event_owner_ctx);
bool uart_link_init(uart_link_context_t *ctx);
void uart_link_on_rx_byte(uart_link_context_t *ctx, uint8_t byte);
void uart_link_poll(uart_link_context_t *ctx);
bool uart_link_send_status(uart_link_context_t *ctx, const protocol_v2_status_t *status);
bool uart_link_send_event(uart_link_context_t *ctx, const protocol_v2_event_t *event);
bool uart_link_send_battery_voltage(uart_link_context_t *ctx, const uint8_t payload[12]);
bool uart_link_send_rf_test_status(uart_link_context_t *ctx, const uint8_t payload[9]);
bool uart_link_send_build_time(uart_link_context_t *ctx, const uint8_t payload[8]);
bool uart_link_send_gpio_state(uart_link_context_t *ctx, uint32_t levels,
                               uint32_t valid_mask);
bool uart_link_send_hid_output(uart_link_context_t *ctx, uint8_t led_mask);
bool uart_link_send_raw(uart_link_context_t *ctx, const uint8_t *data, uint8_t len);
void uart_link_clear_raw(uart_link_context_t *ctx);
bool uart_link_is_busy(const uart_link_context_t *ctx);
bool uart_link_send_ack(uart_link_context_t *ctx, uint8_t type, uint8_t seq,
                        protocol_v2_error_t status);
bool uart_link_send_command(uart_link_context_t *ctx, const protocol_v2_command_t *command);
void uart_link_on_tx_complete(uart_link_context_t *ctx);
void uart_link_tick(uart_link_context_t *ctx, uint32_t now_ms);

#endif
