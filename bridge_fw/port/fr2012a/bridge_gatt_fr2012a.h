/**
  ******************************************************************************
  * @file    bridge_gatt_fr2012a.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 私有桥 GATT 服务对外接口与 UUID 定义声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 服务 0xFFF0：
  *   0xFFF1  Write       接收器 → 模组（主机 LED / 挂起状态）
  *   0xFFF2  Notify      模组 → 接收器（HID 报文）
  *
  * 与 CH58x 的 2.4G 私有链路等价：本芯片只有 BLE 射频，故 `BRIDGE_RADIO_2G4`
  * 用这条 BLE 私有链路承载（见 port/fr2012a/bridge_port_fr2012a.c 的说明）。
  */
#ifndef BRIDGE_GATT_FR2012A_H
#define BRIDGE_GATT_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

#define BRIDGE_GATT_SVC_UUID   0xFFF0u
#define BRIDGE_GATT_RX_UUID    0xFFF1u
#define BRIDGE_GATT_TX_UUID    0xFFF2u

/* 单帧最大载荷：桥协议 payload 上限 64B */
#define BRIDGE_GATT_PAYLOAD_MAX  64u

/**
  * @fn      bridge_gatt_init
  * @brief   把私有桥服务注册到协议栈并清空本地缓冲。
  * @param   None
  * @retval  None
  */
void bridge_gatt_init(void);

/* 链路状态（BLE 适配层在连上/断开时调用） */
/**
  * @fn      bridge_gatt_set_link
  * @brief   同步桥服务的链路状态（BLE 适配层在连上/断开时调用）。
  * @param   conidx: 连接索引
  * @param   up: true 表示链路建立，false 表示断链
  * @retval  None
  */
void bridge_gatt_set_link(uint8_t conidx, bool up);

/* 模组侧：向已订阅的接收器发通知；未订阅/未连接返回 BRIDGE_ERR_STATE */
/**
  * @fn      bridge_gatt_notify
  * @brief   模组侧向已订阅的接收器发送 0xFFF2 通知。
  * @param   data: 待发送数据首地址，非空
  * @param   len: 数据长度，单位字节，不超过 BRIDGE_GATT_PAYLOAD_MAX
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE（未连接或未订阅）
  */
int  bridge_gatt_notify(const uint8_t *data, uint8_t len);

#endif /* BRIDGE_GATT_FR2012A_H */
