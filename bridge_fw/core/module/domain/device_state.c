/**
  ******************************************************************************
  * @file    device_state.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   设备状态对象实现：保存并读写工作模式、通道、链路状态、LED 掩码及电量状态。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组领域层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "device_state.h"

#include <string.h>

#include "protocol_v2.h"

/* ------------------------------ 状态初始化 ------------------------------ */

/**
  * @fn      device_state_init
  * @brief   初始化设备状态对象为默认值（BLE 模式、通道 0、空闲、可重连、电量未知）。
  * @param   state: 设备状态对象指针
  * @retval  None
  */
void device_state_init(device_state_t *state)
{
    if (state == NULL) {
        return;
    }
    memset(state, 0, sizeof(*state));
    state->mode = DEVICE_MODE_BLE;
    state->channel = 0;
    state->link_state = LINK_STATE_IDLE;
    state->link_intent = LINK_INTENT_RECONNECT;
    state->led_mask = 0;
    state->battery_raw = 0u;
    state->battery_percent = 0xFFu; /* 在主控写回之前保持未知 */
    state->battery_state = 0u;
    state->battery_input = 0u;
}

/* ------------------------------ 状态查询 ------------------------------ */

/**
  * @fn      device_state_get_mode
  * @brief   读取当前工作模式。
  * @param   state: 设备状态对象指针
  * @retval  工作模式；state 为空时返回默认值 DEVICE_MODE_BLE
  */
device_mode_t device_state_get_mode(const device_state_t *state)
{
    return (state != NULL) ? state->mode : DEVICE_MODE_BLE;
}

/**
  * @fn      device_state_get_link_state
  * @brief   读取当前链路状态。
  * @param   state: 设备状态对象指针
  * @retval  链路状态；state 为空时返回 LINK_STATE_IDLE
  */
link_state_t device_state_get_link_state(const device_state_t *state)
{
    return (state != NULL) ? state->link_state : LINK_STATE_IDLE;
}

/**
  * @fn      device_state_get_channel
  * @brief   读取当前通道号。
  * @param   state: 设备状态对象指针
  * @retval  通道号；state 为空时返回 0
  */
uint8_t device_state_get_channel(const device_state_t *state)
{
    return (state != NULL) ? state->channel : 0u;
}

/* ------------------------------ 状态更新 ------------------------------ */

/**
  * @fn      device_state_set_link_state
  * @brief   写入链路状态。
  * @param   state: 设备状态对象指针
  * @param   new_state: 新的链路状态
  * @retval  None
  */
void device_state_set_link_state(device_state_t *state, link_state_t new_state)
{
    if (state != NULL) {
        state->link_state = new_state;
    }
}

/**
  * @fn      device_state_set_led_mask
  * @brief   整体覆盖 LED 状态掩码。
  * @param   state: 设备状态对象指针
  * @param   led_mask: 新的 LED 掩码
  * @retval  None
  */
void device_state_set_led_mask(device_state_t *state, uint8_t led_mask)
{
    if (state != NULL) {
        state->led_mask = led_mask;
    }
}

/**
  * @fn      device_state_set_led_bits
  * @brief   按位设置或清除 LED 状态掩码中的指定位。
  * @param   state: 设备状态对象指针
  * @param   mask: 要操作的 LED 位掩码
  * @param   is_set: true: 置位；false: 清零
  * @retval  None
  */
void device_state_set_led_bits(device_state_t *state, uint8_t mask, bool is_set)
{
    if (state == NULL) {
        return;
    }
    if (is_set) {
        state->led_mask |= mask;
    } else {
        state->led_mask = (uint8_t)(state->led_mask & (uint8_t)~mask);
    }
}

/**
  * @fn      device_state_set_battery_status
  * @brief   更新电量百分比与电池状态位，并据此刷新充电/充满 LED 指示位。
  * @param   state: 设备状态对象指针
  * @param   percent: 电量百分比，超过 100 时视为未知（0xFF）
  * @param   battery_state: 电池状态位（充电/充满/低电）
  * @retval  None
  */
void device_state_set_battery_status(device_state_t *state, uint8_t percent,
                                     uint8_t battery_state)
{
    if (state == NULL) {
        return;
    }
    state->battery_percent = (percent <= 100u) ? percent : 0xFFu;
    state->battery_state = battery_state;
    device_state_set_led_bits(state, PROTOCOL_V2_LED_BATTERY_CHARGING,
                              (battery_state & PROTOCOL_V2_BATTERY_STATE_CHARGING) != 0u);
    device_state_set_led_bits(state, PROTOCOL_V2_LED_BATTERY_FULL,
                              (battery_state & PROTOCOL_V2_BATTERY_STATE_FULL) != 0u);
}
