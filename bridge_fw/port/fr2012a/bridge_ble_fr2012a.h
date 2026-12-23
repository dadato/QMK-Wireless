/**
  ******************************************************************************
  * @file    bridge_ble_fr2012a.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A BLE 射频适配层对外接口声明（键盘模组与接收器共用）。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 与 CH58x 的对应关系：
  *   bridge_ch58x_sdk.c 的 sdk_ble_*   → 本文件 bridge_fr_ble_*
  *   bridge_radio_ch58x.c 的 2.4G 通路 → 本文件私有 GATT 链路（0xFFF0）
  *
  * 角色差异（BRIDGE_BOARD_IS_DONGLE）：
  *   键盘模组：BLE 外设（HOGP + 私有桥服务），可连接主机或接收器；
  *   接收器  ：BLE 主机（GATT client），扫描并连接模组，收 HID 报文转 USB。
  */
#ifndef BRIDGE_BLE_FR2012A_H
#define BRIDGE_BLE_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

/* 注册 GAP 回调、安全参数、名称与 GATT 服务（协议栈初始化之后调用） */
/**
  * @fn      bridge_fr_ble_init
  * @brief   注册 GAP 回调、安全参数、设备名与 GATT 服务。
  * @param   None
  * @retval  None
  * @note    必须在协议栈初始化完成之后调用。
  */
void bridge_fr_ble_init(void);

/* 按模式开射频：BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4 */
/**
  * @fn      bridge_fr_ble_start
  * @brief   按模式打开射频：接收器侧扫描/模组侧广播。
  * @param   radio: BRIDGE_RADIO_BLE 或 BRIDGE_RADIO_2G4
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  */
int  bridge_fr_ble_start(uint8_t radio);
/**
  * @fn      bridge_fr_ble_stop
  * @brief   关闭射频（停止广播/扫描）并断开现有链路。
  * @param   None
  * @retval  None
  */
void bridge_fr_ble_stop(void);
/**
  * @fn      bridge_fr_ble_flush_tx
  * @brief   丢弃未提交的发送事务，保留 SDK 在途缓冲待完成事件释放。
  * @param   None
  * @retval  None
  */
void bridge_fr_ble_flush_tx(void);

/**
  * @fn      bridge_fr_ble_is_connected
  * @brief   查询桥链路是否已可收发。
  * @param   None
  * @retval  true 表示链路可用
  */
bool bridge_fr_ble_is_connected(void);

/* HID 报文出站（键盘侧：按长度选 HOGP 报表；接收器侧：写私有桥特征） */
/**
  * @fn      bridge_fr_ble_send
  * @brief   HID 报文出站：键盘侧按长度选 HOGP 报表，接收器侧写私有桥特征。
  * @param   payload: 报表首地址，非空
  * @param   len: 报表长度，单位字节
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_UNSUPPORTED
  */
int  bridge_fr_ble_send(const uint8_t *payload, uint8_t len);

/* 接收器 → 模组：主机 LED / 主机挂起状态（私有桥下行帧） */
/**
  * @fn      bridge_fr_ble_send_led
  * @brief   接收器 → 模组：下发主机 LED 状态帧。
  * @param   leds: LED 位图
  * @retval  同 fr_send_frame（BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY / BRIDGE_OK 等）
  */
int  bridge_fr_ble_send_led(uint8_t leds);
/* BRIDGE_OK 仅表示进入端口发送 FIFO，不代表对端已收到。 */
/**
  * @fn      bridge_fr_ble_send_raw
  * @brief   接收器 → 模组：下发 32B raw HID 帧。
  * @param   payload: 32B 数据首地址
  * @param   len: 长度，单位字节，必须为 32
  * @retval  BRIDGE_ERR_PARAM 或发送队列结果
  * @note    BRIDGE_OK 仅表示进入端口发送 FIFO，不代表对端已收到。
  */
int  bridge_fr_ble_send_raw(const uint8_t *payload, uint8_t len);
/**
  * @fn      bridge_fr_ble_send_host_power
  * @brief   接收器 → 模组：下发主机电源（挂起/唤醒）状态帧。
  * @param   state: 非 0 表示主机在运行，0 表示挂起
  * @retval  同 fr_send_frame
  */
int  bridge_fr_ble_send_host_power(uint8_t state);
/**
  * @fn      bridge_fr_ble_send_ack
  * @brief   接收器 → 模组：回送 ACK 帧（类型/序号/状态）。
  * @param   type: 被确认的帧类型
  * @param   seq: 被确认的帧序号
  * @param   status: 处理结果码
  * @retval  同 fr_send_frame
  */
int  bridge_fr_ble_send_ack(uint8_t type, uint8_t seq, uint8_t status);

/* 配对窗口：键盘重新开广播；接收器清绑定并重新扫描 */
/**
  * @fn      bridge_fr_ble_pair_start
  * @brief   打开配对窗口：键盘重新广播，接收器清绑定并重新扫描。
  * @param   None
  * @retval  None
  */
void bridge_fr_ble_pair_start(void);
/**
  * @fn      bridge_fr_ble_unpair
  * @brief   清除全部绑定信息。
  * @param   None
  * @retval  None
  */
void bridge_fr_ble_unpair(void);

/* 上报周期（ms）→ 连接间隔（下限 7.5ms）；未连接时忽略 */
/**
  * @fn      bridge_fr_ble_set_interval_ms
  * @brief   把上报周期（ms）换算成 BLE 连接间隔并下发。
  * @param   ms: 期望周期，单位毫秒
  * @retval  恒返回 BRIDGE_OK
  * @note    间隔下限 7.5ms，未连接时忽略本次设置。
  */
int  bridge_fr_ble_set_interval_ms(uint16_t ms);

/**
  * @fn      bridge_fr_ble_set_name
  * @brief   更新设备名（超长截断），键盘侧同时重建广播。
  * @param   name: 单字节名称首地址，非空
  * @param   len: 名称长度，单位字节
  * @retval  None
  */
void bridge_fr_ble_set_name(const uint8_t *name, uint8_t len);

/* 主循环服务：接收器断链后自动重新扫描 */
/**
  * @fn      bridge_fr_ble_poll
  * @brief   主循环服务：提交写队列、上报链路状态，接收器断链后自动重新扫描。
  * @param   None
  * @retval  None
  */
void bridge_fr_ble_poll(void);

#endif /* BRIDGE_BLE_FR2012A_H */
