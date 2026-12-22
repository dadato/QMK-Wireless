#include "frame_queue.h"

#include <string.h>

void frame_queue_init(frame_queue_t *queue,
                      uint8_t (*slots)[FRAME_QUEUE_SLOT_SIZE],
                      uint8_t *lengths,
                      uint8_t *priorities,
                      uint8_t capacity)
{
    if (queue == NULL || slots == NULL || lengths == NULL || priorities == NULL) {
        return;
    }
    queue->slots = slots;
    queue->lengths = lengths;
    queue->priorities = priorities;
    queue->capacity = capacity;
    queue->count = 0u;
    queue->dropped_count = 0u;
}

void frame_queue_clear(frame_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }
    queue->count = 0u;
}

bool frame_queue_enqueue(frame_queue_t *queue,
                         frame_priority_t priority,
                         const uint8_t *bytes,
                         uint8_t length)
{
    uint8_t i;

    if (queue == NULL || bytes == NULL || queue->slots == NULL) {
        return false;
    }
    if (length == 0u || length > FRAME_QUEUE_SLOT_SIZE) {
        return false;
    }
    if (queue->count >= queue->capacity) {
        ++queue->dropped_count;
        return false;
    }

    /* 找到第一个优先级低于待入队帧的槽位，插在它前面。 */
    i = queue->count;
    while (i > 0u && queue->priorities[i - 1u] < (uint8_t)priority) {
        --i;
    }

    /* 把 [i, count) 区间整体右移一位，给插入腾出位置。 */
    if (i < queue->count) {
        memmove(&queue->slots[i + 1u],
                &queue->slots[i],
                (size_t)(queue->count - i) * FRAME_QUEUE_SLOT_SIZE);
        memmove(&queue->lengths[i + 1u], &queue->lengths[i], queue->count - i);
        memmove(&queue->priorities[i + 1u], &queue->priorities[i], queue->count - i);
    }

    memcpy(queue->slots[i], bytes, length);
    queue->lengths[i] = length;
    queue->priorities[i] = (uint8_t)priority;
    ++queue->count;
    return true;
}

bool frame_queue_dequeue(frame_queue_t *queue,
                         uint8_t *out_bytes,
                         uint8_t *out_length)
{
    if (queue == NULL || out_bytes == NULL || out_length == NULL) {
        return false;
    }
    if (queue->count == 0u) {
        return false;
    }
    *out_length = queue->lengths[0];
    memcpy(out_bytes, queue->slots[0], *out_length);

    --queue->count;
    if (queue->count > 0u) {
        memmove(&queue->slots[0], &queue->slots[1],
                (size_t)queue->count * FRAME_QUEUE_SLOT_SIZE);
        memmove(&queue->lengths[0], &queue->lengths[1], queue->count);
        memmove(&queue->priorities[0], &queue->priorities[1], queue->count);
    }
    return true;
}

bool frame_queue_drop_lowest(frame_queue_t *queue)
{
    if (queue == NULL || queue->count == 0u) {
        return false;
    }
    /* 条目按优先级降序排列，因此队尾就是优先级最低的那一帧。 */
    --queue->count;
    return true;
}

uint8_t frame_queue_count(const frame_queue_t *queue)
{
    return (queue == NULL) ? 0u : queue->count;
}

bool frame_queue_is_empty(const frame_queue_t *queue)
{
    return (queue == NULL) || (queue->count == 0u);
}
