/**
  ******************************************************************************
  * @file    device_state.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   设备可见状态及其访问接口。
  *          这里的字段是「产品语义」上的状态，链路与电源模块只通过本接口
  *          修改它，避免各自直接改结构体导致状态不一致。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef DEVICE_STATE_H
#define DEVICE_STATE_H

#include "common_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
  * @brief  设备可见状态：对外上报与指示灯显示的唯一数据来源。
  */
typedef struct {
    device_mode_t mode;         /*!< 当前工作模式 */
    uint8_t channel;            /*!< 当前 BLE 通道号 */
    link_state_t link_state;    /*!< 当前链路状态 */
    link_intent_t link_intent;  /*!< 当前链路意图（回连／配对） */
    uint8_t led_mask;           /*!< 指示灯掩码 */
    bool is_offline;            /*!< 是否处于离线模式 */
    uint16_t battery_raw;       /*!< 电池 ADC 原始值 */
    uint8_t battery_percent;    /*!< 电量百分比 0..100 */
    uint8_t battery_state;      /*!< 电量状态位（充电／充满／低电） */
    uint8_t battery_input;      /*!< 外部输入的充电／充满位 */
    uint8_t active_report_id;   /*!< 最近一次使用的报表 ID */
    uint8_t status_seq;         /*!< STATUS 帧序号 */
} device_state_t;

/* 把设备状态恢复为出厂初值。 */
void device_state_init(device_state_t *state);
/* 读取当前工作模式。 */
device_mode_t device_state_get_mode(const device_state_t *state);
/* 读取当前链路状态。 */
link_state_t device_state_get_link_state(const device_state_t *state);
/* 读取当前通道号。 */
uint8_t device_state_get_channel(const device_state_t *state);
/* 设置链路状态。 */
void device_state_set_link_state(device_state_t *state, link_state_t new_state);
/* 整体覆盖指示灯掩码。 */
void device_state_set_led_mask(device_state_t *state, uint8_t led_mask);
/* 按位掩码设置或清除指示灯。 */
void device_state_set_led_bits(device_state_t *state, uint8_t mask, bool is_set);
/* 设置电量百分比与状态位。 */
void device_state_set_battery_status(device_state_t *state, uint8_t percent,
                                     uint8_t battery_state);

#ifdef __cplusplus
}
#endif

#endif
