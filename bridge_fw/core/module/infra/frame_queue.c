/**
  ******************************************************************************
  * @file    frame_queue.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   按优先级排序的编码帧发送队列实现。
  *          队列始终保持优先级降序，出队即取当前最要紧的待发帧，
  *          队列满时通过丢弃最低优先级帧实现背压消减。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组基础设施层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "frame_queue.h"

#include <string.h>

/* ------------------------------ 初始化与清空 ------------------------------ */

/**
  * @fn      frame_queue_init
  * @brief   把调用方提供的槽位、长度、优先级三块后备数组绑定到队列并清空计数。
  * @param   queue: 待初始化的队列对象
  * @param   slots: 槽位数组，尺寸为 capacity × FRAME_QUEUE_SLOT_SIZE 字节
  * @param   lengths: 各槽位有效长度数组，容量 capacity 项
  * @param   priorities: 各槽位优先级数组，容量 capacity 项
  * @param   capacity: 队列可容纳的帧数
  * @retval  None
  * @note    队列本身不持有内存，所有存储都由调用方静态分配。
  */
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

/**
  * @fn      frame_queue_clear
  * @brief   丢弃队列中全部待发帧，仅把条目数清零。
  * @param   queue: 目标队列对象
  * @retval  None
  * @note    槽位内容不做擦除，后续入队会直接覆盖。
  */
void frame_queue_clear(frame_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }
    queue->count = 0u;
}

/* ------------------------------ 入队与出队 ------------------------------ */

/**
  * @fn      frame_queue_enqueue
  * @brief   把一帧已编码数据按优先级插入到合适位置，维持队列的降序排列。
  * @param   queue: 目标队列对象
  * @param   priority: 该帧的发送优先级，数值越大越优先
  * @param   bytes: 已编码帧数据
  * @param   length: 帧字节数，不得超过 FRAME_QUEUE_SLOT_SIZE
  * @retval  true 表示入队成功；false 表示参数非法或队列已满
  * @note    队列满时该帧不会被接受，dropped_count 自增，不存在静默丢帧。
  */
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

/**
  * @fn      frame_queue_dequeue
  * @brief   弹出队首即优先级最高的帧，并把后续条目整体前移一位。
  * @param   queue: 目标队列对象
  * @param   out_bytes: 帧数据的输出缓冲区，容量至少 FRAME_QUEUE_SLOT_SIZE 字节
  * @param   out_length: 输出该帧的字节数
  * @retval  true 表示出队成功；false 表示队列为空或参数非法
  */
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

/* ------------------------------ 状态查询 ------------------------------ */

/**
  * @fn      frame_queue_drop_lowest
  * @brief   丢弃队尾即优先级最低的一帧，用于队列满时的背压消减。
  * @param   queue: 目标队列对象
  * @retval  true 表示已丢弃一帧；false 表示队列为空或参数非法
  */
bool frame_queue_drop_lowest(frame_queue_t *queue)
{
    if (queue == NULL || queue->count == 0u) {
        return false;
    }
    /* 条目按优先级降序排列，因此队尾就是优先级最低的那一帧。 */
    --queue->count;
    return true;
}

/**
  * @fn      frame_queue_count
  * @brief   返回队列中当前的待发帧数量。
  * @param   queue: 目标队列对象
  * @retval  待发帧数量；队列为空指针时返回 0
  */
uint8_t frame_queue_count(const frame_queue_t *queue)
{
    return (queue == NULL) ? 0u : queue->count;
}

/**
  * @fn      frame_queue_is_empty
  * @brief   判断队列是否已无待发帧。
  * @param   queue: 目标队列对象
  * @retval  true 表示队列为空（含空指针的情形）
  */
bool frame_queue_is_empty(const frame_queue_t *queue)
{
    return (queue == NULL) || (queue->count == 0u);
}
