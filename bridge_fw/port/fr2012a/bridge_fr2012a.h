/**
  ******************************************************************************
  * @file    bridge_fr2012a.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 端口内部接口：BLE / USB 适配层向 core 上抛事件与数据的入口，
  *          并提供桥链路帧的 CRC32 校验工具。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* FR2012A 端口内部接口：BLE / USB 适配层 → core 的上抛入口。
 *
 * 与 port/ch58x/bridge_ch58x.h 同构（仅芯片相关部分不同）：
 *   射频事件与数据都由 BLE 回调（任务上下文）经这里交给 core，
 *   避免 core 反向依赖任何厂商头文件。
 */
#ifndef BRIDGE_FR2012A_H
#define BRIDGE_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

#include "bridge_config.h"

/* ------------------------------ 桥链路帧定义 ------------------------------ */

/* 帧最大长度与帧类型码：HID 报文 / Raw HID 透传 / LED 状态 / 对端状态 / 主机电源事件 */
#define FR_FRAME_MAX 64u
#define FR_FRAME_HID 0x21u
#define FR_FRAME_RAW 0x27u
#define FR_FRAME_LED 0x25u
#define FR_FRAME_STATUS 0x20u
#define FR_FRAME_HOST_POWER 0x2Bu

/**
  * @fn      bridge_fr_frame_crc
  * @brief   计算桥链路帧的反射 CRC32（poly 0xEDB88320，首尾异或）。
  * @param   data: 待计算数据首地址
  * @param   len: 待计算数据长度（字节）
  * @retval  标准 CRC32 结果
  * @note    以 inline 形式提供，供端口层在解析帧时直接校验，避免跨文件调用开销。
  */
static inline uint32_t bridge_fr_frame_crc(const uint8_t *data, uint8_t len)
{
    uint32_t crc = 0xFFFFFFFFu;
    while (len-- != 0u) {
        crc ^= *data++;
        for (uint8_t bit = 0u; bit < 8u; bit++) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* ------------------------------ 连接状态（BLE 适配层维护，port 层查询） ------------------------------ */

/**
  * @fn      bridge_fr2012a_set_connected
  * @brief   由 BLE 适配层更新无线链路连接状态。
  * @param   on: true 表示已连接，false 表示已断开
  * @retval  None
  */
void bridge_fr2012a_set_connected(bool on);
/**
  * @fn      bridge_fr2012a_connected
  * @brief   查询当前无线链路是否处于连接状态。
  * @param   None
  * @retval  true 表示已连接
  */
bool bridge_fr2012a_connected(void);

/* ------------------------------ 射频事件 / 数据入口（BLE 回调上下文） ------------------------------ */
/* 取值 BRIDGE_RADIO_EVT_*（见 bridge_mode.h） */
/**
  * @fn      bridge_fr2012a_radio_evt
  * @brief   把 BLE 回调中产生的射频事件上报给 core 的模式管理模块。
  * @param   evt: 事件码，取值 BRIDGE_RADIO_EVT_*（见 bridge_mode.h）
  * @retval  None
  * @note    非法事件码会被直接忽略；接收器在断开事件时额外清理本地 USB 报文缓存。
  */
void bridge_fr2012a_radio_evt(uint8_t evt);

/* 对端下发的 HID 报文：
 *   Dongle → 键盘上报的 HID 报文，转 USB HID 给主机；
 *   键盘   → 主机 Output Report（LED），回传 SK32。 */
/**
  * @fn      bridge_fr2012a_hid_in
  * @brief   处理对端下发的 HID 报文：接收器侧校验帧后转 USB HID 上报主机。
  * @param   payload: 帧负载指针
  * @param   len: 帧总长度（字节）
  * @retval  None
  */
void bridge_fr2012a_hid_in(const uint8_t *payload, uint8_t len);

/* 私有桥链路（GATT 0xFFF0/0xFFF1）收到的字节：
 *   Dongle → 键盘上报的 HID 报文（同 hid_in）；
 *   键盘   → 接收器下发的主机 LED / 挂起状态。 */
/**
  * @fn      bridge_fr2012a_link_rx
  * @brief   处理私有桥链路（GATT 0xFFF0/0xFFF1）收到的字节流。
  * @param   payload: 数据指针
  * @param   len: 数据长度（字节）
  * @retval  None
  * @note    接收器侧在此转交 bridge_fr2012a_hid_in() 做帧校验与分发。
  */
void bridge_fr2012a_link_rx(const uint8_t *payload, uint8_t len);

#endif /* BRIDGE_FR2012A_H */
