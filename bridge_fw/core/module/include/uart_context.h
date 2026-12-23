/**
  ******************************************************************************
  * @file    uart_context.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   协议 UART 上下文与接口定义。
  *          负责与主控之间的 V2 帧收发：中断驱动接收、环形缓冲吸收、
  *          严格停等重传、按优先级排队发送以及各类帧的封装下发。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef UART_CONTEXT_H
#define UART_CONTEXT_H

#include "common_types.h"
#include "hal_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 容量与超时 ------------------------------ */

#define UART_LINK_TX_QUEUE_DEPTH 8u     /*!< 发送队列深度 */
#define UART_LINK_RAW_QUEUE_DEPTH 8u    /*!< RAW 报表队列深度 */
/*
 * 必须是 2 的幂，并且要明显大于 PROTOCOL_V2_MAX_FRAME_SIZE：
 * 接收是中断驱动的，主循环被 BLE 协议栈占住时靠这个环吸收字节。
 */
#define UART_LINK_RX_RING_SIZE   256u   /*!< 接收环形缓冲字节数 */
#define UART_LINK_RX_TIMEOUT_MS  20u    /*!< 半帧接收超时，超时复位解码器 */
#define UART_LINK_ACK_TIMEOUT_MS 120u   /*!< 等待 ACK 的超时时间 */
#define UART_LINK_ACK_RETRY_MAX  2u     /*!< ACK 超时后的最大重传次数 */

/* ------------------------------ 发送优先级 ------------------------------ */

/**
  * @brief  发送队列优先级，数值越小越先发送。
  */
typedef enum {
    UART_LINK_TX_PRIORITY_ACK = 0,  /*!< 应答最优先，尽快释放主控的停等窗口 */
    UART_LINK_TX_PRIORITY_EVENT,    /*!< 事件次之 */
    UART_LINK_TX_PRIORITY_COMMAND,  /*!< 转发命令 */
    UART_LINK_TX_PRIORITY_HID,      /*!< HID 报表 */
    UART_LINK_TX_PRIORITY_STATUS,   /*!< 周期状态最低 */
} uart_link_tx_priority_t;

/**
  * @brief  发送队列中的一个槽位。
  */
typedef struct {
    protocol_v2_frame_t frame;          /*!< 待发送的帧表示 */
    uart_link_tx_priority_t priority;   /*!< 发送优先级 */
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];    /*!< 编码后的待发字节流 */
    uint16_t raw_len;                   /*!< 编码后的字节数 */
    uint8_t retry_count;                /*!< 已重传次数 */
    uint32_t last_sent_ms;              /*!< 最近一次发出时刻，单位 ms */
    uint32_t enqueue_order;             /*!< 入队序号，用于同优先级内保持先后 */
    bool is_ack_required;               /*!< 该帧需要主控应答 */
    bool is_pending_ack;                /*!< 正在等待应答 */
    bool is_in_use;                     /*!< 槽位已被占用 */
    bool is_reserved; /* 业务回调期间预留 ACK，禁止提前发送。 */
} uart_link_tx_slot_t;

/* ------------------------------ UART 链路上下文 ------------------------------ */

/**
  * @brief  协议 UART 链路上下文：接收环、发送队列与统计计数。
  */
typedef struct {
    const hal_context_t *hal;           /*!< 指向 HAL 函数表 */
    app_event_cb_t event_cb;            /*!< 事件投递回调 */
    void *event_owner_ctx;              /*!< 回调时原样传回的拥有者上下文 */
    protocol_v2_decoder_t decoder;      /*!< V2 帧解码器 */
    uint8_t rx_ring[UART_LINK_RX_RING_SIZE];        /*!< 接收环形缓冲 */
    uint8_t rx_gap_before[UART_LINK_RX_RING_SIZE];  /*!< 记录每个字节前是否发生过溢出 */
    volatile uint8_t rx_head;           /*!< 接收环写指针（中断侧推进） */
    volatile uint8_t rx_tail;           /*!< 接收环读指针（主循环侧推进） */
    uart_link_tx_slot_t tx_queue[UART_LINK_TX_QUEUE_DEPTH];  /*!< 发送队列 */
    uint8_t raw_queue[UART_LINK_RAW_QUEUE_DEPTH][PROTOCOL_V2_RAW_SIZE];  /*!< 待发 RAW 报表队列 */
    uint8_t raw_head;                   /*!< RAW 队列读下标 */
    uint8_t raw_count;                  /*!< RAW 队列当前条数 */
    uint32_t num_raw_overflow;          /*!< RAW 队列溢出次数 */
    uint8_t seq;                        /*!< 下一个待用的帧序号 */
    int8_t active_tx_index;             /*!< 正在发送的槽位下标，-1 表示空闲 */
    protocol_v2_frame_t event_payload;  /*!< 事件回调期间使用的帧暂存区 */
    /* 严格停等：仅保存最后一次成功受理的完整帧，不按时间失效。 */
    protocol_v2_frame_t last_accepted_frame;    /*!< 最后被受理的帧，用于重复帧幂等重放 */
    bool last_accepted_valid;           /*!< last_accepted_frame 是否有效 */
    uint32_t tx_order;                  /*!< 发送入队序号计数器 */
    volatile uint32_t last_rx_byte_ms;  /*!< 最近一次收到字节的时刻，单位 ms */
    volatile bool tx_complete_pending;  /*!< 发送完成标志，等待主循环消费 */
    uint32_t num_rx_bytes;              /*!< 累计接收字节数 */
    uint32_t num_rx_frames;             /*!< 累计成功解出的帧数 */
    uint32_t num_rx_errors;             /*!< 累计接收错误数 */
    uint32_t num_tx_dropped;            /*!< 累计因队列满而丢弃的帧数 */
    bool is_receiving;                  /*!< 串口接收已打开 */
        /*
     * 接收中断丢弃过字节时置位；主循环据此复位解码器，
     * 避免一个被截断的帧把紧随其后的帧一起毒掉。
     */
    volatile bool rx_overflow;
} uart_link_context_t;

/* ------------------------------ 接口函数声明 ------------------------------ */

/* 绑定 HAL 与事件回调，不做任何硬件初始化。 */
void uart_link_context_init(uart_link_context_t *ctx,
                            const hal_context_t *hal,
                            app_event_cb_t event_cb,
                            void *event_owner_ctx);
/* 打开串口与接收中断，失败返回 false。 */
bool uart_link_init(uart_link_context_t *ctx);
/* 接收中断入口：把字节压入环形缓冲，溢出时置位标志。 */
void uart_link_on_rx_byte(uart_link_context_t *ctx, uint8_t byte);
/* 主循环轮询：从环形缓冲解帧、派发事件并推进发送队列。 */
void uart_link_poll(uart_link_context_t *ctx);
/* 下发 STATUS 状态帧。 */
bool uart_link_send_status(uart_link_context_t *ctx, const protocol_v2_status_t *status);
/* 下发 EVENT 事件帧。 */
bool uart_link_send_event(uart_link_context_t *ctx, const protocol_v2_event_t *event);
/* 下发电池电压详情帧。 */
bool uart_link_send_battery_voltage(uart_link_context_t *ctx, const uint8_t payload[12]);
/* 下发射频测试状态帧。 */
bool uart_link_send_rf_test_status(uart_link_context_t *ctx, const uint8_t payload[9]);
/* 下发编译日期时间帧。 */
bool uart_link_send_build_time(uart_link_context_t *ctx, const uint8_t payload[8]);
/* 下发引脚电平快照帧。 */
bool uart_link_send_gpio_state(uart_link_context_t *ctx, uint32_t levels,
                               uint32_t valid_mask);
/* 下发 HID 输出（指示灯）帧。 */
bool uart_link_send_hid_output(uart_link_context_t *ctx, uint8_t led_mask);
/* 入队一条 RAW 报表。 */
bool uart_link_send_raw(uart_link_context_t *ctx, const uint8_t *data, uint8_t len);
/* 清空 RAW 报表队列。 */
void uart_link_clear_raw(uart_link_context_t *ctx);
/* 查询链路是否仍有待发数据或正在等应答。 */
bool uart_link_is_busy(const uart_link_context_t *ctx);
/* 为指定类型的指定序号构造并下发 ACK。 */
bool uart_link_send_ack(uart_link_context_t *ctx, uint8_t type, uint8_t seq,
                        protocol_v2_error_t status);
/* 下发命令帧（用于向接收器转发配置）。 */
bool uart_link_send_command(uart_link_context_t *ctx, const protocol_v2_command_t *command);
/* 发送完成回调：推进队列并结束停等窗口。 */
void uart_link_on_tx_complete(uart_link_context_t *ctx);
/* 周期节拍：处理接收超时、ACK 超时重传与字段刷新。 */
void uart_link_tick(uart_link_context_t *ctx, uint32_t now_ms);

#endif
