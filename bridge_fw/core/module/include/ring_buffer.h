/**
  ******************************************************************************
  * @file    ring_buffer.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   无锁字节环形缓冲。
  *          用于中断接收与主循环处理之间的字节搬运，按单写单读模型设计。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef RING_BUFFER_H
#define RING_BUFFER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * 字节环形缓冲。
 *
 * 占用数用独立的 volatile 计数跟踪，所以每个槽位都能用上，
 * head == tail 的歧义由 count 消解。
 * 只有接收路径写入、只有主循环读出，
 * volatile 索引让这在单核 Cortex-M 上是安全的。
 */
typedef struct {
    uint8_t *buffer;                    /*!< 后备存储数组，由调用方提供 */
    uint16_t capacity;                  /*!< 容量（字节数），必须大于 1 */
    volatile uint16_t head;             /*!< 写指针，仅写入方推进 */
    volatile uint16_t tail;             /*!< 读指针，仅读出方推进 */
    volatile uint16_t count;            /*!< 当前占用字节数 */
    volatile uint32_t overflow_count;   /*!< 累计因写满而丢弃的字节数 */
} ring_buffer_t;

/** 把后备数组绑到环上。capacity 必须大于 1。 */
void ring_buffer_init(ring_buffer_t *rb, uint8_t *storage, uint16_t capacity);

/** 复位为空，不动后备数组。 */
void ring_buffer_reset(ring_buffer_t *rb);

/** 压入一个字节；满时返回 false（该字节被丢弃，溢出计数自增）。 */
bool ring_buffer_push(ring_buffer_t *rb, uint8_t byte);

/** 取出一个字节；空时返回 false。 */
bool ring_buffer_pop(ring_buffer_t *rb, uint8_t *out_byte);

/** 只看不取；空时返回 false。 */
bool ring_buffer_peek(const ring_buffer_t *rb, uint8_t *out_byte);

/* 返回当前占用的字节数。 */
uint16_t ring_buffer_count(const ring_buffer_t *rb);
/* 查询缓冲是否为空。 */
bool ring_buffer_is_empty(const ring_buffer_t *rb);
/* 查询缓冲是否已满。 */
bool ring_buffer_is_full(const ring_buffer_t *rb);

#ifdef __cplusplus
}
#endif

#endif
