/**
  ******************************************************************************
  * @file    ring_buffer.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   字节环形缓冲实现。
  *          为逐字节到达的数据流（UART 接收等）提供定长存储，
  *          用独立计数消解 head == tail 造成的满/空歧义。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组基础设施层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "ring_buffer.h"

#include <stddef.h>

/* ------------------------------ 初始化与复位 ------------------------------ */

/**
  * @fn      ring_buffer_init
  * @brief   把调用方提供的后备数组绑定到环形缓冲，并清零索引与溢出统计。
  * @param   rb: 待初始化的环形缓冲对象
  * @param   storage: 后备存储区，由调用方静态分配
  * @param   capacity: 后备存储区字节数
  * @retval  None
  * @note    capacity 必须大于 1；参数非法时直接返回，对象保持不可用状态。
  */
void ring_buffer_init(ring_buffer_t *rb, uint8_t *storage, uint16_t capacity)
{
    if (rb == NULL || storage == NULL || capacity <= 1u) {
        return;
    }
    rb->buffer = storage;
    rb->capacity = capacity;
    rb->head = 0u;
    rb->tail = 0u;
    rb->count = 0u;
    rb->overflow_count = 0u;
}

/**
  * @fn      ring_buffer_reset
  * @brief   清空缓冲区内容，不动后备数组与溢出计数。
  * @param   rb: 目标环形缓冲对象
  * @retval  None
  * @note    复位后历史溢出统计仍保留，便于诊断链路质量。
  */
void ring_buffer_reset(ring_buffer_t *rb)
{
    if (rb == NULL) {
        return;
    }
    rb->head = 0u;
    rb->tail = 0u;
    rb->count = 0u;
}

/* ------------------------------ 数据存取 ------------------------------ */

/**
  * @fn      ring_buffer_push
  * @brief   压入一个字节到队尾，成功时推进 head 与计数。
  * @param   rb: 目标环形缓冲对象
  * @param   byte: 待写入的字节
  * @retval  true 表示写入成功；false 表示缓冲已满或对象未初始化
  * @note    缓冲满时该字节被丢弃，overflow_count 自增，供上层统计链路丢包。
  */
bool ring_buffer_push(ring_buffer_t *rb, uint8_t byte)
{
    if (rb == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count >= rb->capacity) {
        ++rb->overflow_count;
        return false;
    }
    rb->buffer[rb->head] = byte;
    rb->head = (uint16_t)((rb->head + 1u) % rb->capacity);
    ++rb->count;
    return true;
}

/**
  * @fn      ring_buffer_pop
  * @brief   从队头取出一个字节，成功时推进 tail 并递减计数。
  * @param   rb: 目标环形缓冲对象
  * @param   out_byte: 取出的字节的输出位置
  * @retval  true 表示取出成功；false 表示缓冲为空或参数非法
  * @note    空缓冲时不会改动 out_byte 的内容。
  */
bool ring_buffer_pop(ring_buffer_t *rb, uint8_t *out_byte)
{
    if (rb == NULL || out_byte == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count == 0u) {
        return false;
    }
    *out_byte = rb->buffer[rb->tail];
    rb->tail = (uint16_t)((rb->tail + 1u) % rb->capacity);
    --rb->count;
    return true;
}

/* ------------------------------ 状态查询 ------------------------------ */

/**
  * @fn      ring_buffer_peek
  * @brief   读取队头字节但不摘除，用于解析前预看数据。
  * @param   rb: 目标环形缓冲对象
  * @param   out_byte: 队头字节的输出位置
  * @retval  true 表示读取成功；false 表示缓冲为空或参数非法
  */
bool ring_buffer_peek(const ring_buffer_t *rb, uint8_t *out_byte)
{
    if (rb == NULL || out_byte == NULL || rb->buffer == NULL) {
        return false;
    }
    if (rb->count == 0u) {
        return false;
    }
    *out_byte = rb->buffer[rb->tail];
    return true;
}

/**
  * @fn      ring_buffer_count
  * @brief   返回当前缓冲区内的有效字节数。
  * @param   rb: 目标环形缓冲对象
  * @retval  有效字节数；对象为空指针时返回 0
  */
uint16_t ring_buffer_count(const ring_buffer_t *rb)
{
    return (rb == NULL) ? 0u : rb->count;
}

/**
  * @fn      ring_buffer_is_empty
  * @brief   判断缓冲区是否已无待取字节。
  * @param   rb: 目标环形缓冲对象
  * @retval  true 表示空（含空指针的情形）
  */
bool ring_buffer_is_empty(const ring_buffer_t *rb)
{
    return (rb == NULL) || (rb->count == 0u);
}

/**
  * @fn      ring_buffer_is_full
  * @brief   判断缓冲区是否已无空槽可写。
  * @param   rb: 目标环形缓冲对象
  * @retval  true 表示已满；空指针按未满处理
  */
bool ring_buffer_is_full(const ring_buffer_t *rb)
{
    return (rb != NULL) && (rb->count >= rb->capacity);
}
