#ifndef FRAME_QUEUE_H
#define FRAME_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 单个编码帧的容量必须容纳最大的 V2 帧（6 + 64 + 4）。 */
#define FRAME_QUEUE_SLOT_SIZE   74u

/** 数值越大优先级越高，取值顺序与协议帧类型保持一致。 */
typedef enum {
    FRAME_PRIORITY_STATUS  = 0u,
    FRAME_PRIORITY_HID     = 1u,
    FRAME_PRIORITY_COMMAND = 2u,
    FRAME_PRIORITY_EVENT   = 3u,
    FRAME_PRIORITY_ACK     = 4u,
} frame_priority_t;

/**
 * 有界、按优先级排序的编码帧发送队列。
 *
 * 始终按优先级降序排列（同优先级内保持入队先后），
 * 因此出队拿到的永远是当前最要紧的待发帧。
 * 队列本身不持有内存：槽位、长度、优先级三块后备数组由调用方提供。
 */
typedef struct {
    uint8_t (*slots)[FRAME_QUEUE_SLOT_SIZE];
    uint8_t *lengths;
    uint8_t *priorities;
    uint8_t capacity;
    uint8_t count;
    volatile uint32_t dropped_count;
} frame_queue_t;

/**
 * 绑定后备数组。槽位数组需为 capacity × FRAME_QUEUE_SLOT_SIZE 字节，
 * 长度数组和优先级数组各需 capacity 项。
 */
void frame_queue_init(frame_queue_t *queue,
                      uint8_t (*slots)[FRAME_QUEUE_SLOT_SIZE],
                      uint8_t *lengths,
                      uint8_t *priorities,
                      uint8_t capacity);

void frame_queue_clear(frame_queue_t *queue);

/**
 * 入队一帧已编码的数据。队列满时返回 false：该帧不会被接受，
 * dropped_count 会自增，不存在静默丢帧。
 */
bool frame_queue_enqueue(frame_queue_t *queue,
                         frame_priority_t priority,
                         const uint8_t *bytes,
                         uint8_t length);

/** 弹出优先级最高的帧；队列为空时返回 false。 */
bool frame_queue_dequeue(frame_queue_t *queue,
                         uint8_t *out_bytes,
                         uint8_t *out_length);

/** 丢弃优先级最低的帧（队列满时的背压消减）。 */
bool frame_queue_drop_lowest(frame_queue_t *queue);

uint8_t frame_queue_count(const frame_queue_t *queue);
bool frame_queue_is_empty(const frame_queue_t *queue);

#ifdef __cplusplus
}
#endif

#endif
