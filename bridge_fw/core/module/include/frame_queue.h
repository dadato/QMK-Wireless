/**
  ******************************************************************************
  * @file    frame_queue.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   有界、按优先级排序的编码帧发送队列。
  *          队列不持有内存，槽位与元数据数组全部由调用方提供，
  *          因此可以在无动态分配的环境下使用。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef FRAME_QUEUE_H
#define FRAME_QUEUE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 单个编码帧的容量必须容纳最大的 V2 帧（6 + 64 + 4）。 */
#define FRAME_QUEUE_SLOT_SIZE   74u     /*!< 单个槽位的字节数 */

/** 数值越大优先级越高，取值顺序与协议帧类型保持一致。 */
typedef enum {
    FRAME_PRIORITY_STATUS  = 0u,    /*!< 周期状态帧，优先级最低 */
    FRAME_PRIORITY_HID     = 1u,    /*!< HID 报表 */
    FRAME_PRIORITY_COMMAND = 2u,    /*!< 命令帧 */
    FRAME_PRIORITY_EVENT   = 3u,    /*!< 事件帧 */
    FRAME_PRIORITY_ACK     = 4u,    /*!< 应答帧，优先级最高 */
} frame_priority_t;

/**
 * 有界、按优先级排序的编码帧发送队列。
 *
 * 始终按优先级降序排列（同优先级内保持入队先后），
 * 因此出队拿到的永远是当前最要紧的待发帧。
 * 队列本身不持有内存：槽位、长度、优先级三块后备数组由调用方提供。
 */
typedef struct {
    uint8_t (*slots)[FRAME_QUEUE_SLOT_SIZE];    /*!< 槽位数组，指向 capacity 个槽 */
    uint8_t *lengths;                           /*!< 每个槽位的有效字节数 */
    uint8_t *priorities;                        /*!< 每个槽位的优先级 */
    uint8_t capacity;                           /*!< 队列容量（槽位数） */
    uint8_t count;                              /*!< 当前已入队帧数 */
    volatile uint32_t dropped_count;            /*!< 累计因队满丢弃的帧数 */
} frame_queue_t;

/**
  * @fn      frame_queue_init
  * @brief   绑定后备数组并清空队列
  * @param   queue: 待初始化的队列
  * @param   slots: 槽位数组，容量为 capacity × FRAME_QUEUE_SLOT_SIZE 字节
  * @param   lengths: 长度数组，capacity 项
  * @param   priorities: 优先级数组，capacity 项
  * @param   capacity: 队列容量
  * @retval  None
  * @note    绑定后队列不再拷贝数据指针，后备数组必须与队列同生命周期。
  */
void frame_queue_init(frame_queue_t *queue,
                      uint8_t (*slots)[FRAME_QUEUE_SLOT_SIZE],
                      uint8_t *lengths,
                      uint8_t *priorities,
                      uint8_t capacity);

/**
  * @fn      frame_queue_clear
  * @brief   清空队列中的所有帧，保留已绑定的后备数组
  * @param   queue: 目标队列
  * @retval  None
  */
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

/* 返回当前队列中的帧数。 */
uint8_t frame_queue_count(const frame_queue_t *queue);
/* 查询队列是否为空。 */
bool frame_queue_is_empty(const frame_queue_t *queue);

#ifdef __cplusplus
}
#endif

#endif
