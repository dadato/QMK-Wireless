/**
  ******************************************************************************
  * @file    common_types.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   各模块共享的基础类型定义。
  *          包含设备模式、链路状态、链路意图、应用事件与事件回调原型，
  *          不依赖任何具体外设或 SDK。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef COMMON_TYPES_H
#define COMMON_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 设备模式 ------------------------------ */

/**
  * @brief  设备工作模式。
  */
typedef enum {
    DEVICE_MODE_BLE = 0,        /*!< BLE 无线模式 */
    DEVICE_MODE_DONGLE = 1,     /*!< 2.4G 接收器模式 */
    DEVICE_MODE_USB = 2,        /*!< USB 直连模式 */
} device_mode_t;

/* ------------------------------ 链路状态 ------------------------------ */

/**
  * @brief  无线链路状态。
  */
typedef enum {
    LINK_STATE_IDLE = 0,        /*!< 空闲，未开始广播 */
    LINK_STATE_ADVERTISING = 1, /*!< 正在广播 */
    LINK_STATE_CONNECTING = 2,  /*!< 已发起连接，等待建立 */
    LINK_STATE_CONNECTED = 3,   /*!< 已连接 */
    LINK_STATE_OFFLINE = 4,     /*!< 离线（人为关闭无线） */
} link_state_t;

/* ------------------------------ 链路意图 ------------------------------ */

/**
  * @brief  链路意图：决定广播类型与配对行为。
  */
typedef enum {
    LINK_INTENT_NONE = 0,           /*!< 无明确意图 */
    LINK_INTENT_RECONNECT = 1,      /*!< 回连已绑定主机 */
    LINK_INTENT_PAIRING = 2,        /*!< 进入配对 */
    LINK_INTENT_CLEAR_BONDING = 3,  /*!< 清除配对信息 */
} link_intent_t;

/* ------------------------------ 应用事件 ------------------------------ */

/**
  * @brief  应用事件编号。
  */
typedef enum {
    APP_EVENT_LINK_STATE_CHANGED = 0x10,    /*!< 链路状态变化 */
    APP_EVENT_HID_REPORT_RECEIVED = 0x11,   /*!< 收到 HID 输入报表 */
    APP_EVENT_COMMAND_RECEIVED = 0x12,      /*!< 收到命令帧 */
    APP_EVENT_BATTERY_UPDATED = 0x13,       /*!< 电量更新 */
    APP_EVENT_HID_OUTPUT_RECEIVED = 0x14,   /*!< 收到 HID 输出（指示灯） */
    APP_EVENT_USB_PLUG_IN = 0x15,           /*!< USB 插入 */
    APP_EVENT_USB_PLUG_OUT = 0x16,          /*!< USB 拔出 */
    APP_EVENT_PROTOCOL_ERROR = 0x17,        /*!< 协议解析错误 */
    APP_EVENT_RAW_REPORT_RECEIVED = 0x18,   /*!< 收到 RAW 报表 */
    APP_EVENT_BATTERY_STATUS_CHANGED = 0x19,/*!< 电量状态位变化 */
} app_event_id_t;

/**
  * @brief  应用事件优先级。
  */
typedef enum {
    APP_EVENT_PRIORITY_LOW = 0,     /*!< 低优先级 */
    APP_EVENT_PRIORITY_NORMAL = 1,  /*!< 普通优先级 */
    APP_EVENT_PRIORITY_HIGH = 2,    /*!< 高优先级 */
} app_event_priority_t;

/**
  * @brief  一条应用事件。
  */
typedef struct {
    app_event_id_t id;              /*!< 事件编号 */
    app_event_priority_t priority;  /*!< 事件优先级 */
    const void *payload;            /*!< 指向事件载荷，仅在回调期间有效 */
    uint8_t payload_len;            /*!< 载荷字节数 */
} app_event_t;

/**
  * @brief  应用事件回调原型
  * @param  owner_ctx: 注册时传入的拥有者上下文
  * @param  event:     待处理的事件
  * @param  user_data: 调用方提供的附加数据（通常用于回填处理结果）
  */
typedef void (*app_event_cb_t)(void *owner_ctx, const app_event_t *event, void *user_data);

#ifdef __cplusplus
}
#endif

#endif
