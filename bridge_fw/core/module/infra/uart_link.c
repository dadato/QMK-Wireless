/**
  ******************************************************************************
  * @file    uart_link.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘与主控之间 UART 链路的收发管理实现。
  *          负责字节流接收与解码、业务事件分发、带优先级与 ACK 重传的发送队列，
  *          以及与 HAL 串口驱动的回调对接。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组基础设施层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "uart_context.h"

#include <string.h>

#include "v2_debug.h"

/* 前置声明：发送调度与入队内部接口相互调用，先声明再实现。 */
static void start_next_send(uart_link_context_t *ctx);
static uart_link_tx_slot_t *enqueue_frame_internal(uart_link_context_t *ctx,
    const protocol_v2_frame_t *frame, uart_link_tx_priority_t priority,
    bool is_ack_required, bool is_reserved);

/* ------------------------------ HAL 回调适配 ------------------------------ */

/**
  * @fn      hal_rx_byte_cb
  * @brief   HAL 接收中断的字节回调入口，转交给链路层缓冲。
  * @param   owner_ctx: 注册时传入的链路上下文
  * @param   byte: 新收到的字节
  * @retval  None
  */
static void hal_rx_byte_cb(void *owner_ctx, uint8_t byte)
{
    uart_link_on_rx_byte((uart_link_context_t *)owner_ctx, byte);
}

/**
  * @fn      hal_tx_done_cb
  * @brief   HAL 发送完成回调入口，转交给链路层做发送收尾。
  * @param   owner_ctx: 注册时传入的链路上下文
  * @retval  None
  */
static void hal_tx_done_cb(void *owner_ctx)
{
    uart_link_on_tx_complete((uart_link_context_t *)owner_ctx);
}

/* ------------------------------ 初始化 ------------------------------ */

/**
  * @fn      uart_link_context_init
  * @brief   清空链路上下文并记录 HAL、事件回调与事件宿主上下文，复位解码器。
  * @param   ctx: 待初始化的链路上下文
  * @param   hal: HAL 上下文，提供串口与系统时基
  * @param   event_cb: 业务事件回调，可为 NULL
  * @param   event_owner_ctx: 事件回调的宿主上下文
  * @retval  None
  * @note    active_tx_index 置 -1 表示当前没有正在发送的槽位。
  */
void uart_link_context_init(uart_link_context_t *ctx, const hal_context_t *hal,
                            app_event_cb_t event_cb, void *event_owner_ctx)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->active_tx_index = -1;
    ctx->hal = hal;
    ctx->event_cb = event_cb;
    ctx->event_owner_ctx = event_owner_ctx;
    protocol_v2_decoder_init(&ctx->decoder);
}

/**
  * @fn      uart_link_init
  * @brief   以 921600 波特率打开串口，注册收发回调并启动接收。
  * @param   ctx: 已由 uart_link_context_init 初始化的链路上下文
  * @retval  true 表示串口初始化并成功进入接收状态
  * @note    波特率与主控侧固定匹配，改动必须两端同步。
  */
bool uart_link_init(uart_link_context_t *ctx)
{
    if (ctx == NULL || ctx->hal == NULL || ctx->hal->uart == NULL ||
        !ctx->hal->uart->init(921600u)) {
        return false;
    }
    ctx->hal->uart->register_rx_cb(hal_rx_byte_cb, ctx);
    ctx->hal->uart->register_tx_done_cb(hal_tx_done_cb, ctx);
    return ctx->hal->uart->start_receive();
}

/* ------------------------------ 接收帧校验 ------------------------------ */

/**
  * @fn      frame_requires_ack
  * @brief   判断某个类型的帧是否需要本端回 ACK。
  * @param   frame: 待判定的帧
  * @retval  true 表示需要应答
  * @note    取值范围限定在已定义类型内，且 ACK 自身不再要求应答，避免互相应答死循环。
  */
static bool frame_requires_ack(const protocol_v2_frame_t *frame)
{
    return frame->type >= PROTOCOL_V2_TYPE_STATUS &&
           frame->type <= PROTOCOL_V2_TYPE_RAW &&
           frame->type != PROTOCOL_V2_TYPE_ACK;
}

/**
  * @fn      validate_received_frame
  * @brief   在业务处理前对收到的帧做类型相关的载荷长度核对。
  * @param   frame: 待校验的帧
  * @retval  PROTOCOL_V2_ERR_OK 表示合法；否则返回具体错误码
  * @note    HID_INPUT 的报告长度按报告号查固定表，与主控侧描述符保持一致；
  *          只校验本端会消费的类型，其余类型交给分发逻辑忽略。
  */
static protocol_v2_error_t validate_received_frame(const protocol_v2_frame_t *frame)
{
    static const uint8_t hid_lengths[] = {8u, 31u, 4u, 2u, 1u};

    switch (frame->type) {
    case PROTOCOL_V2_TYPE_COMMAND:
        return protocol_v2_validate_command(frame);
    case PROTOCOL_V2_TYPE_HID_INPUT:
        if (frame->payload_len < 3u || frame->payload[0] < 1u ||
            frame->payload[0] > 5u || frame->payload[1] != 0u ||
            frame->payload[2] != hid_lengths[frame->payload[0] - 1u] ||
            frame->payload_len != 3u + frame->payload[2]) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        break;
    case PROTOCOL_V2_TYPE_RAW:
        if (frame->payload_len != PROTOCOL_V2_RAW_SIZE) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        break;
    case PROTOCOL_V2_TYPE_HID_OUTPUT:
        if (frame->payload_len != 1u) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        break;
    case PROTOCOL_V2_TYPE_STATUS:
    case PROTOCOL_V2_TYPE_GPIO_STATE:
        if (frame->payload_len != 8u) {
            return PROTOCOL_V2_ERR_BAD_LENGTH;
        }
        break;
    default:
        break;
    }
    return PROTOCOL_V2_ERR_OK;
}

/**
  * @fn      is_duplicate
  * @brief   判断新帧是否与上一次成功受理的帧完全一致。
  * @param   ctx: 链路上下文
  * @param   frame: 待判定的帧
  * @retval  true 表示是重复帧
  * @note    用于发送端超时重传时只补 ACK、不重复执行业务。
  */
static bool is_duplicate(const uart_link_context_t *ctx, const protocol_v2_frame_t *frame)
{
    const protocol_v2_frame_t *last = &ctx->last_accepted_frame;

    return ctx->last_accepted_valid && last->type == frame->type &&
           last->seq == frame->seq && last->payload_len == frame->payload_len &&
           memcmp(last->payload, frame->payload, frame->payload_len) == 0;
}

/* ------------------------------ ACK 处理 ------------------------------ */

/**
  * @fn      reserve_ack
  * @brief   先为收到的帧预留一个 ACK 发送槽，暂以 BUSY 结果占位。
  * @param   ctx: 链路上下文
  * @param   received: 被应答的帧
  * @retval  预留成功的槽位指针；无空槽时返回 NULL
  * @note    先占槽但不发送；回调产生的 STATUS/EVENT 不能夺走此槽。
  */
static uart_link_tx_slot_t *reserve_ack(uart_link_context_t *ctx,
                                      const protocol_v2_frame_t *received)
{
    protocol_v2_frame_t frame;
    protocol_v2_ack_t ack;

    ack.ack_type = received->type;
    ack.ack_seq = received->seq;
    ack.status = PROTOCOL_V2_ERR_BUSY;
    if (!protocol_v2_build_ack(ctx->seq++, &ack, &frame)) {
        return NULL;
    }
    /* 先占槽但不发送；回调产生的 STATUS/EVENT 不能夺走此槽。 */
    return enqueue_frame_internal(ctx, &frame, UART_LINK_TX_PRIORITY_ACK, false, true);
}

/**
  * @fn      finish_ack
  * @brief   把业务处理结果写进预留槽，重新编码并解除预留以允许发送。
  * @param   ctx: 链路上下文
  * @param   slot: reserve_ack 返回的预留槽
  * @param   status: 业务处理结果
  * @retval  None
  * @note    预留槽在 is_reserved 清零后才会被发送调度器选中。
  */
static void finish_ack(uart_link_context_t *ctx, uart_link_tx_slot_t *slot,
                       protocol_v2_error_t status)
{
    slot->frame.payload[2] = (uint8_t)status;
    slot->raw_len = protocol_v2_encode(&slot->frame, slot->raw, sizeof(slot->raw));
    slot->is_reserved = false;
    start_next_send(ctx);
}

/**
  * @fn      publish_error
  * @brief   把协议错误包装成 EVENT 帧回到主控，并打印调试日志。
  * @param   ctx: 链路上下文
  * @param   error: 协议错误码
  * @retval  None
  * @note    事件本身不保证入队成功，此处刻意忽略返回值，避免错误上报再次引发错误。
  */
static void publish_error(uart_link_context_t *ctx, protocol_v2_error_t error)
{
    protocol_v2_event_t event;

    RF_V2_DBG_W("[RF][UART] protocol error=%d\r\n", (int)error);
    memset(&event, 0, sizeof(event));
    event.event_id = PROTOCOL_V2_EVT_PROTOCOL_ERROR;
    event.param_len = 1u;
    event.params[0] = (uint8_t)error;
    (void)uart_link_send_event(ctx, &event);
}

/* ------------------------------ 帧分发 ------------------------------ */

/**
  * @fn      dispatch_frame
  * @brief   校验收到的帧，为需要应答的帧预留 ACK 槽，再向业务层投递事件。
  * @param   ctx: 链路上下文
  * @param   frame: 已通过 CRC 校验的解码帧
  * @retval  None
  * @note    无 ACK 槽时绝不执行业务，交给发送端重试；
  *          业务回调只能同步填写处理结果，结果指针在回调返回后即失效。
  */
static void dispatch_frame(uart_link_context_t *ctx, const protocol_v2_frame_t *frame)
{
    app_event_t event;
    protocol_v2_error_t error = PROTOCOL_V2_ERR_BUSY;
    uart_link_tx_slot_t *ack_slot = NULL;
    uint8_t i;

    ++ctx->num_rx_frames;
    if (frame_requires_ack(frame)) {
        error = validate_received_frame(frame);
        if (error != PROTOCOL_V2_ERR_OK) {
            ++ctx->num_rx_errors;
            (void)uart_link_send_ack(ctx, frame->type, frame->seq, error);
            return;
        }
    }
    if (frame_requires_ack(frame)) {
        ack_slot = reserve_ack(ctx, frame);
        if (ack_slot == NULL) {
            return; /* 无 ACK 槽时绝不执行业务，交给发送端重试。 */
        }
        if (is_duplicate(ctx, frame)) {
            finish_ack(ctx, ack_slot, PROTOCOL_V2_ERR_OK);
            return;
        }
        /* 回调未填写结果时，HID/RAW 默认 BUSY，其余明确拒绝。 */
        error = (frame->type == PROTOCOL_V2_TYPE_HID_INPUT ||
                 frame->type == PROTOCOL_V2_TYPE_RAW) ? PROTOCOL_V2_ERR_BUSY :
                                                       PROTOCOL_V2_ERR_UNKNOWN_TYPE;
    }

    memset(&event, 0, sizeof(event));
    switch (frame->type) {
    case PROTOCOL_V2_TYPE_COMMAND:
        event.id = APP_EVENT_COMMAND_RECEIVED;
        event.priority = APP_EVENT_PRIORITY_HIGH;
        break;
    case PROTOCOL_V2_TYPE_HID_INPUT:
        event.id = APP_EVENT_HID_REPORT_RECEIVED;
        event.priority = APP_EVENT_PRIORITY_HIGH;
        break;
    case PROTOCOL_V2_TYPE_RAW:
        event.id = APP_EVENT_RAW_REPORT_RECEIVED;
        event.priority = APP_EVENT_PRIORITY_HIGH;
        break;
    case PROTOCOL_V2_TYPE_ACK:
        if (frame->payload_len != 3u) {
            ++ctx->num_rx_errors;
            return;
        }
        for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
            uart_link_tx_slot_t *slot = &ctx->tx_queue[i];
            if (slot->is_in_use && slot->is_ack_required &&
                (slot->is_pending_ack || slot->retry_count > 0u) &&
                slot->frame.type == frame->payload[0] && slot->frame.seq == frame->payload[1]) {
                slot->is_pending_ack = false;
                if (ctx->active_tx_index != (int8_t)i) {
                    slot->is_in_use = false;
                }
                if (frame->payload[2] != PROTOCOL_V2_ERR_OK) {
                    RF_V2_DBG_W("[RF][UART] reception rejected status=%d\r\n", (int)frame->payload[2]);
                }
                break;
            }
        }
        return;
    case PROTOCOL_V2_TYPE_HID_OUTPUT:
        event.id = APP_EVENT_HID_OUTPUT_RECEIVED;
        event.priority = APP_EVENT_PRIORITY_NORMAL;
        break;
    default:
        if (ack_slot != NULL) {
            finish_ack(ctx, ack_slot, error);
        }
        return;
    }
    ctx->event_payload = *frame;
    event.payload = &ctx->event_payload;
    event.payload_len = frame->payload_len;
    if (ctx->event_cb != NULL) {
        /* 结果指针仅在同步回调期间有效，不得保存或异步填写。 */
        ctx->event_cb(ctx->event_owner_ctx, &event, ack_slot != NULL ? &error : NULL);
    }
    if (ack_slot != NULL) {
        if (error == PROTOCOL_V2_ERR_OK) {
            ctx->last_accepted_frame = *frame;
            ctx->last_accepted_valid = true;
        }
        finish_ack(ctx, ack_slot, error);
    }
}

/* ------------------------------ 接收路径 ------------------------------ */

/**
  * @fn      uart_link_on_rx_byte
  * @brief   接收中断上下文中把字节压入接收环，并记录其前方是否出现超时空隙。
  * @param   ctx: 链路上下文
  * @param   byte: 新到达的字节
  * @retval  None
  * @note    环形缓冲满时置 rx_overflow 并计入错误计数，由主循环统一复位解码器；
  *          空隙标记让主循环能在帧间超时处丢弃半截帧、重新对齐 SOF。
  */
void uart_link_on_rx_byte(uart_link_context_t *ctx, uint8_t byte)
{
    uint8_t next;
    uint8_t gap_before = 0u;

    if (ctx == NULL) {
        return;
    }
    if (ctx->hal != NULL && ctx->hal->system != NULL) {
        uint32_t now = ctx->hal->system->get_tick_ms();
        gap_before = (uint32_t)(now - ctx->last_rx_byte_ms) > UART_LINK_RX_TIMEOUT_MS;
        ctx->last_rx_byte_ms = now;
    }
    ++ctx->num_rx_bytes;
    next = (uint8_t)((ctx->rx_head + 1u) % UART_LINK_RX_RING_SIZE);
    if (next == ctx->rx_tail) {
        ctx->rx_overflow = true;
        ++ctx->num_rx_errors;
        return;
    }
    ctx->rx_ring[ctx->rx_head] = byte;
    ctx->rx_gap_before[ctx->rx_head] = gap_before;
    ctx->rx_head = next;
}

/**
  * @fn      uart_link_poll
  * @brief   主循环侧把接收环里的字节逐个喂给解码器，并分发解出的帧。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    溢出发生后先整体丢弃环内残留再复位解码器，避免半截帧污染后续帧；
  *          末尾更新 is_receiving，供 tick 判断是否需要做接收超时复位。
  */
void uart_link_poll(uart_link_context_t *ctx)
{
    protocol_v2_frame_t frame;
    protocol_v2_decode_result_t result;

    if (ctx == NULL) {
        return;
    }
    if (ctx->rx_overflow) {
        ctx->rx_overflow = false;
        protocol_v2_decoder_reset(&ctx->decoder);
        ctx->rx_tail = ctx->rx_head;
        ctx->is_receiving = false;
        return;
    }
    while (ctx->rx_head != ctx->rx_tail) {
        if (ctx->rx_gap_before[ctx->rx_tail]) {
            protocol_v2_decoder_reset(&ctx->decoder);
        }
        uint8_t byte = ctx->rx_ring[ctx->rx_tail];
        /* BAD_LENGTH at the final CRC byte still supplies a CRC-checked frame.
         * Route it through reception validation to ACK its type/sequence. Header
         * length errors have no complete frame and retain the protocol event. */
        bool complete_frame = ctx->decoder.state == PROTOCOL_V2_RX_CRC &&
                              ctx->decoder.crc_received == PROTOCOL_V2_CRC_SIZE - 1u;
        ctx->rx_tail = (uint8_t)((ctx->rx_tail + 1u) % UART_LINK_RX_RING_SIZE);
        result = protocol_v2_decoder_feed(&ctx->decoder, byte, &frame);
        if (result == PROTOCOL_V2_DECODE_BAD_LENGTH && complete_frame) {
            dispatch_frame(ctx, &frame);
            continue;
        }
        switch (result) {
        case PROTOCOL_V2_DECODE_FRAME_READY:
            dispatch_frame(ctx, &frame);
            break;
        case PROTOCOL_V2_DECODE_BAD_CRC:
            ++ctx->num_rx_errors;
            publish_error(ctx, PROTOCOL_V2_ERR_BAD_CRC);
            break;
        case PROTOCOL_V2_DECODE_BAD_LENGTH:
            ++ctx->num_rx_errors;
            publish_error(ctx, PROTOCOL_V2_ERR_BAD_LENGTH);
            break;
        case PROTOCOL_V2_DECODE_BAD_VERSION:
            ++ctx->num_rx_errors;
            publish_error(ctx, PROTOCOL_V2_ERR_UNSUPPORTED_VERSION);
            break;
        case PROTOCOL_V2_DECODE_UNKNOWN_TYPE:
            ++ctx->num_rx_errors;
            publish_error(ctx, PROTOCOL_V2_ERR_UNKNOWN_TYPE);
            break;
        default:
            break;
        }
    }
    ctx->is_receiving = ctx->decoder.state != PROTOCOL_V2_RX_WAIT_SOF0;
}

/**
  * @fn      start_next_send
  * @brief   在发送空闲时从队列中挑出优先级最高、入队最早的槽位交给 HAL 发送。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    等待 ACK 与预留中的槽位不参与挑选；
  *          需要应答的帧发出后置 is_pending_ack，由 tick 负责超时重传。
  */
static void start_next_send(uart_link_context_t *ctx)
{
    uart_link_tx_slot_t *best = NULL;
    uint8_t best_index = 0u;
    uint8_t i;

    if (ctx->hal == NULL || ctx->hal->uart == NULL || ctx->active_tx_index >= 0 ||
        ctx->hal->uart->is_send_busy()) {
        return;
    }
    for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
        uart_link_tx_slot_t *slot = &ctx->tx_queue[i];
        if (!slot->is_in_use || slot->is_pending_ack || slot->is_reserved) {
            continue;
        }
        if (best == NULL || slot->priority < best->priority ||
            (slot->priority == best->priority &&
             (int32_t)(slot->enqueue_order - best->enqueue_order) < 0)) {
            best = slot;
            best_index = i;
        }
    }
    if (best != NULL && ctx->hal->uart->send(best->raw, best->raw_len) == best->raw_len) {
        ctx->active_tx_index = (int8_t)best_index;
        best->last_sent_ms = ctx->hal->system != NULL ? ctx->hal->system->get_tick_ms() : 0u;
        best->is_pending_ack = best->is_ack_required;
    }
}

/**
  * @fn      enqueue_frame_internal
  * @brief   把帧编码后写入空闲槽位；无空槽时按优先级挤占低优先级槽位。
  * @param   ctx: 链路上下文
  * @param   frame: 待发送的帧
  * @param   priority: 发送优先级
  * @param   is_ack_required: 该帧是否需要等待对端 ACK
  * @param   is_reserved: 是否只预留槽位暂不参与发送
  * @retval  写入成功的槽位指针；无处可放时返回 NULL
  * @note    正在发送、已预留、需 ACK 以及 RAW 帧的槽位不可被挤占；
  *          RAW 帧本身也因不可重传而不参与挤占；丢弃普通帧时 num_tx_dropped 自增。
  */
static uart_link_tx_slot_t *enqueue_frame_internal(uart_link_context_t *ctx,
    const protocol_v2_frame_t *frame, uart_link_tx_priority_t priority,
    bool is_ack_required, bool is_reserved)
{
    uart_link_tx_slot_t *slot = NULL;
    uint8_t i;
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];
    uint16_t encoded;

    if (ctx == NULL || ctx->hal == NULL || ctx->hal->uart == NULL) {
        return NULL;
    }
    encoded = protocol_v2_encode(frame, raw, sizeof(raw));
    if (encoded == 0u) {
        return NULL;
    }
    for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
        if (!ctx->tx_queue[i].is_in_use) {
            slot = &ctx->tx_queue[i];
            break;
        }
    }
    if (slot == NULL) {
        for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
            uart_link_tx_slot_t *candidate = &ctx->tx_queue[i];
            if (ctx->active_tx_index == (int8_t)i || candidate->is_reserved || candidate->is_ack_required ||
                candidate->frame.type == PROTOCOL_V2_TYPE_RAW || candidate->priority <= priority) {
                continue;
            }
            if (slot == NULL || candidate->priority > slot->priority) {
                slot = candidate;
            }
        }
        if (slot == NULL && frame->type == PROTOCOL_V2_TYPE_RAW) {
            return NULL;
        }
        ++ctx->num_tx_dropped;
        if (slot == NULL) {
            return NULL;
        }
    }
    memset(slot, 0, sizeof(*slot));
    slot->frame = *frame;
    memcpy(slot->raw, raw, encoded);
    slot->raw_len = encoded;
    slot->priority = priority;
    slot->enqueue_order = ctx->tx_order++;
    slot->is_ack_required = is_ack_required;
    slot->is_in_use = true;
    slot->is_reserved = is_reserved;
    if (!is_reserved) {
        start_next_send(ctx);
    }
    return slot;
}

/**
  * @fn      enqueue_frame
  * @brief   enqueue_frame_internal 的薄封装，按普通（非预留）方式入队。
  * @param   ctx: 链路上下文
  * @param   frame: 待发送的帧
  * @param   priority: 发送优先级
  * @param   is_ack_required: 该帧是否需要等待对端 ACK
  * @retval  true 表示入队成功
  */
static bool enqueue_frame(uart_link_context_t *ctx, const protocol_v2_frame_t *frame,
                          uart_link_tx_priority_t priority, bool is_ack_required)
{
    return enqueue_frame_internal(ctx, frame, priority, is_ack_required, false) != NULL;
}

/* ------------------------------ 各类帧的发送接口 ------------------------------ */

/**
  * @fn      uart_link_send_battery_voltage
  * @brief   以 STATUS 优先级发送 BATTERY_VOLTAGE 帧。
  * @param   ctx: 链路上下文
  * @param   payload: 12 字节电池电压载荷
  * @retval  true 表示入队成功
  * @note    不检查空指针，调用方须保证 ctx 与 payload 有效。
  */
bool uart_link_send_battery_voltage(uart_link_context_t *ctx, const uint8_t payload[12])
{
    protocol_v2_frame_t frame;

    memset(&frame, 0, sizeof(frame));
    frame.type = PROTOCOL_V2_TYPE_BATTERY_VOLTAGE;
    frame.seq = ctx->seq++;
    frame.payload_len = 12u;
    memcpy(frame.payload, payload, 12u);
    return enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_STATUS, false);
}

/**
  * @fn      uart_link_send_rf_test_status
  * @brief   以 STATUS 优先级发送 RF_TEST_STATUS 帧。
  * @param   ctx: 链路上下文
  * @param   payload: 9 字节射频测试状态载荷
  * @retval  true 表示入队成功
  * @note    不检查空指针，调用方须保证 ctx 与 payload 有效。
  */
bool uart_link_send_rf_test_status(uart_link_context_t *ctx, const uint8_t payload[9])
{
    protocol_v2_frame_t frame;

    memset(&frame, 0, sizeof(frame));
    frame.type = PROTOCOL_V2_TYPE_RF_TEST_STATUS;
    frame.seq = ctx->seq++;
    frame.payload_len = 9u;
    memcpy(frame.payload, payload, 9u);
    return enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_STATUS, false);
}

/**
  * @fn      uart_link_send_build_time
  * @brief   以 STATUS 优先级发送 BUILD_TIME 帧，供主控核对固件构建时间。
  * @param   ctx: 链路上下文
  * @param   payload: 8 字节构建时间载荷
  * @retval  true 表示入队成功
  */
bool uart_link_send_build_time(uart_link_context_t *ctx, const uint8_t payload[8])
{
    protocol_v2_frame_t frame;

    if (ctx == NULL || payload == NULL) {
        return false;
    }
    memset(&frame, 0, sizeof(frame));
    frame.type = PROTOCOL_V2_TYPE_BUILD_TIME;
    frame.seq = ctx->seq++;
    frame.payload_len = 8u;
    memcpy(frame.payload, payload, 8u);
    return enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_STATUS, false);
}

/**
  * @fn      uart_link_send_status
  * @brief   以 STATUS 优先级发送链路状态帧。
  * @param   ctx: 链路上下文
  * @param   status: 状态结构体
  * @retval  true 表示入队成功
  */
bool uart_link_send_status(uart_link_context_t *ctx, const protocol_v2_status_t *status)
{
    protocol_v2_frame_t frame;
    return ctx != NULL && protocol_v2_build_status(ctx->seq++, status, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_STATUS, false);
}

/**
  * @fn      uart_link_send_event
  * @brief   以 EVENT 优先级发送事件帧，用于上报链路与业务变化。
  * @param   ctx: 链路上下文
  * @param   event: 事件结构体
  * @retval  true 表示入队成功
  */
bool uart_link_send_event(uart_link_context_t *ctx, const protocol_v2_event_t *event)
{
    protocol_v2_frame_t frame;
    return ctx != NULL && protocol_v2_build_event(ctx->seq++, event, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_EVENT, false);
}

/**
  * @fn      uart_link_send_gpio_state
  * @brief   以 STATUS 优先级发送 GPIO 电平快照帧。
  * @param   ctx: 链路上下文
  * @param   levels: 各引脚电平
  * @param   valid_mask: 参与上报的引脚掩码
  * @retval  true 表示入队成功
  */
bool uart_link_send_gpio_state(uart_link_context_t *ctx, uint32_t levels, uint32_t valid_mask)
{
    protocol_v2_frame_t frame;
    return ctx != NULL && protocol_v2_build_gpio_state(ctx->seq++, levels, valid_mask, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_STATUS, false);
}

/**
  * @fn      uart_link_send_hid_output
  * @brief   以 EVENT 优先级发送 HID 输出（LED 状态）帧给主控。
  * @param   ctx: 链路上下文
  * @param   led_mask: LED 状态掩码
  * @retval  true 表示入队成功
  */
bool uart_link_send_hid_output(uart_link_context_t *ctx, uint8_t led_mask)
{
    protocol_v2_frame_t frame;
    return ctx != NULL && protocol_v2_build_hid_output(ctx->seq++, led_mask, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_EVENT, false);
}

/* ------------------------------ RAW 帧队列 ------------------------------ */

/**
  * @fn      uart_link_send_raw
  * @brief   把一帧无线原始报文放入 RAW 待发队列，由 tick 统一装帧发送。
  * @param   ctx: 链路上下文
  * @param   data: 原始报文字节
  * @param   len: 报文长度，必须等于 PROTOCOL_V2_RAW_SIZE
  * @retval  true 表示已入队；false 表示队列已满或参数非法
  * @note    队列深度独立于发送队列，满时 num_raw_overflow 自增，供诊断无线侧拥塞。
  */
bool uart_link_send_raw(uart_link_context_t *ctx, const uint8_t *data, uint8_t len)
{
    uint8_t tail;

    if (ctx == NULL || data == NULL || len != PROTOCOL_V2_RAW_SIZE) {
        return false;
    }
    if (ctx->raw_count == UART_LINK_RAW_QUEUE_DEPTH) {
        ++ctx->num_raw_overflow;
        return false;
    }
    tail = (uint8_t)((ctx->raw_head + ctx->raw_count) % UART_LINK_RAW_QUEUE_DEPTH);
    memcpy(ctx->raw_queue[tail], data, PROTOCOL_V2_RAW_SIZE);
    ++ctx->raw_count;
    return true;
}

/**
  * @fn      uart_link_clear_raw
  * @brief   清空 RAW 待发队列，并释放已入队但尚未开始发送的 RAW 槽位。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    正在发送的那个槽位保持不动，避免把在途帧一并作废。
  */
void uart_link_clear_raw(uart_link_context_t *ctx)
{
    uint8_t i;

    if (ctx == NULL) {
        return;
    }
    ctx->raw_head = 0u;
    ctx->raw_count = 0u;
    for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
        uart_link_tx_slot_t *slot = &ctx->tx_queue[i];
        if (slot->is_in_use && slot->frame.type == PROTOCOL_V2_TYPE_RAW &&
            ctx->active_tx_index != (int8_t)i) {
            slot->is_in_use = false;
        }
    }
}

/**
  * @fn      service_raw_queue
  * @brief   尽力把 RAW 待发队列里的报文逐个转成帧入队，直到队列空或发送队列满。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    入队失败即停止本轮搬运，未搬走的报文留在 RAW 队列里等下一拍；
  *          序号只在入队成功后自增，保证线程序号连续。
  *          RAW 不可重传（主机的 VIA/RAW 请求丢了不会重发），因此按 ACK 级
  *          优先级入队：只有 ACK 槽不可被挤占，其余 COMMAND/HID/EVENT/STATUS
  *          槽都可让位，避免高频 EVENT 帧把 8 条 RAW 队列撑满后整批丢弃。
  */
static void service_raw_queue(uart_link_context_t *ctx)
{
    protocol_v2_frame_t frame;

    while (ctx->raw_count > 0u) {
        if (!protocol_v2_build_raw(ctx->seq, ctx->raw_queue[ctx->raw_head],
                                   PROTOCOL_V2_RAW_SIZE, &frame) ||
            !enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_ACK, false)) {
            break;
        }
        ++ctx->seq;
        ctx->raw_head = (uint8_t)((ctx->raw_head + 1u) % UART_LINK_RAW_QUEUE_DEPTH);
        --ctx->raw_count;
    }
}

/* ------------------------------ ACK 发送与忙状态 ------------------------------ */

/**
  * @fn      uart_link_send_ack
  * @brief   以最高优先级构造并发送一个 ACK 帧。
  * @param   ctx: 链路上下文
  * @param   type: 被应答帧的类型
  * @param   seq: 被应答帧的序号
  * @param   status: 处理结果
  * @retval  true 表示入队成功
  */
bool uart_link_send_ack(uart_link_context_t *ctx, uint8_t type, uint8_t seq, protocol_v2_error_t status)
{
    protocol_v2_frame_t frame;
    protocol_v2_ack_t ack;
    ack.ack_type = type;
    ack.ack_seq = seq;
    ack.status = (uint8_t)status;
    return ctx != NULL && protocol_v2_build_ack(ctx->seq++, &ack, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_ACK, false);
}

/**
  * @fn      uart_link_is_busy
  * @brief   判断链路是否仍有待发数据（RAW 队列、发送队列或 HAL 正在发送）。
  * @param   ctx: 链路上下文
  * @retval  true 表示忙
  * @note    供上层在进入休眠前确认链路已排空。
  */
bool uart_link_is_busy(const uart_link_context_t *ctx)
{
    uint8_t i;
    if (ctx == NULL) {
        return false;
    }
    if (ctx->raw_count != 0u || ctx->active_tx_index >= 0 ||
        (ctx->hal != NULL && ctx->hal->uart != NULL &&
         ctx->hal->uart->is_send_busy != NULL && ctx->hal->uart->is_send_busy())) {
        return true;
    }
    for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
        if (ctx->tx_queue[i].is_in_use) {
            return true;
        }
    }
    return false;
}

/**
  * @fn      uart_link_send_command
  * @brief   以 COMMAND 优先级发送命令帧，并要求对端回 ACK。
  * @param   ctx: 链路上下文
  * @param   command: 命令结构体
  * @retval  true 表示入队成功
  * @note    本端发出的命令是唯一需要等待 ACK 的帧类型，超时由 tick 重传。
  */
bool uart_link_send_command(uart_link_context_t *ctx, const protocol_v2_command_t *command)
{
    protocol_v2_frame_t frame;
    return ctx != NULL && protocol_v2_build_command(ctx->seq++, command, &frame) &&
           enqueue_frame(ctx, &frame, UART_LINK_TX_PRIORITY_COMMAND, true);
}

/* ------------------------------ 发送完成与周期调度 ------------------------------ */

/**
  * @fn      uart_link_on_tx_complete
  * @brief   记录“发送完成”事件，真正的收尾推迟到 tick 中处理。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    回调可能来自中断上下文，这里只置标志，避免在中断里改动队列。
  */
void uart_link_on_tx_complete(uart_link_context_t *ctx)
{
    if (ctx != NULL) {
        ctx->tx_complete_pending = true;
    }
}

/**
  * @fn      service_tx_complete
  * @brief   在 HAL 确认发送结束后释放当前槽位并触发下一次发送。
  * @param   ctx: 链路上下文
  * @retval  None
  * @note    仍需等待 ACK 的槽位不释放，保留给 tick 判断超时重传；
  *          HAL 报告仍在发送时本轮不处理，留到下一拍。
  */
static void service_tx_complete(uart_link_context_t *ctx)
{
    if (!ctx->tx_complete_pending ||
        (ctx->hal != NULL && ctx->hal->uart != NULL &&
         ctx->hal->uart->is_send_busy != NULL && ctx->hal->uart->is_send_busy())) {
        return;
    }
    ctx->tx_complete_pending = false;
    if (ctx->active_tx_index >= 0) {
        uart_link_tx_slot_t *slot = &ctx->tx_queue[(uint8_t)ctx->active_tx_index];
        if (!slot->is_pending_ack) {
            slot->is_in_use = false;
        }
        ctx->active_tx_index = -1;
    }
    start_next_send(ctx);
}

/**
  * @fn      uart_link_tick
  * @brief   链路周期任务：处理发送完成、接收超时复位、ACK 超时重传、RAW 搬运与下一次发送。
  * @param   ctx: 链路上下文
  * @param   now_ms: 当前系统毫秒时基
  * @retval  None
  * @note    重传次数达到 UART_LINK_ACK_RETRY_MAX 后丢弃该槽并上报 ACK_TIMEOUT；
  *          重传只是重新排进优先级队列，让更紧急的帧有机会先走。
  */
void uart_link_tick(uart_link_context_t *ctx, uint32_t now_ms)
{
    uint8_t i;

    if (ctx == NULL) {
        return;
    }
    service_tx_complete(ctx);
    if (ctx->is_receiving && (uint32_t)(now_ms - ctx->last_rx_byte_ms) > UART_LINK_RX_TIMEOUT_MS) {
        protocol_v2_decoder_reset(&ctx->decoder);
        ctx->is_receiving = false;
    }
    for (i = 0u; i < UART_LINK_TX_QUEUE_DEPTH; ++i) {
        uart_link_tx_slot_t *slot = &ctx->tx_queue[i];
        if (!slot->is_in_use || !slot->is_pending_ack || ctx->active_tx_index == (int8_t)i ||
            (uint32_t)(now_ms - slot->last_sent_ms) <= UART_LINK_ACK_TIMEOUT_MS) {
            continue;
        }
        if (slot->retry_count < UART_LINK_ACK_RETRY_MAX) {
            /* Re-enter the priority FIFO; failed HAL starts stay queued. */
            ++slot->retry_count;
            slot->is_pending_ack = false;
            slot->enqueue_order = ctx->tx_order++;
        } else {
            slot->is_in_use = false;
            publish_error(ctx, PROTOCOL_V2_ERR_ACK_TIMEOUT);
        }
    }
    service_raw_queue(ctx);
    start_next_send(ctx);
}
