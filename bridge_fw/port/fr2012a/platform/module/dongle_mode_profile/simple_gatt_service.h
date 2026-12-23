/**
  ******************************************************************************
  * @file    simple_gatt_service.h
  * @author  FreqChip Firmware Team / QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   Dongle 侧 FFF0 透传服务头文件：属性索引、UUID 与导出接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef SP_GATT_PROFILE_H
#define SP_GATT_PROFILE_H

#include "gatt_api.h"
#include "gatt_sig_uuid.h"

/**
  * @brief  FFF0 服务属性表索引。
  * @note   SP_IDX_NB 为属性总数，同时作为属性表数组长度。
  */
enum {
    SP_IDX_SERVICE,
    SP_IDX_RX_DECLARATION,
    SP_IDX_RX_VALUE,
    SP_IDX_TX_DECLARATION,
    SP_IDX_TX_VALUE,
    SP_IDX_TX_CFG,
    SP_IDX_NB,
};

/* 服务与特征 UUID 分配：0xFFF0 服务，0xFFF1 主机下行（写），0xFFF2 设备上行（通知）。 */
#define SP_SVC_UUID 0xFFF0
#define SP_RX_UUID  0xFFF1
#define SP_TX_UUID  0xFFF2

/* FFF0 服务属性表。 */
extern const gatt_attribute_t simple_profile_att_table[];
/* 当前可用的通知信用数（等于剩余可用的协议栈发送缓冲个数）。 */
extern uint16_t nb_report;

/**
  * @fn      sp_gatt_add_service
  * @brief   注册 FFF0 服务并初始化 protocol_v2 解码器。
  * @param   None
  * @retval  None
  */
void sp_gatt_add_service(void);

/**
  * @fn      dongle_mode_sent_data
  * @brief   通过 TX 特征以通知方式下发一帧 protocol_v2 数据。
  * @param   data: 待发送数据首地址
  * @param   len: 待发送长度
  * @retval  1 表示已提交通知；0 表示条件不满足、被拒绝
  */
uint8_t dongle_mode_sent_data(const uint8_t *data, uint8_t len);

/**
  * @fn      sp_send_raw
  * @brief   把一段 32 字节 VIA 原始报文封装成 RAW 帧，从 TX 特征通知给主机。
  * @param   data: 原始报文字节
  * @param   len: 报文长度，必须等于 PROTOCOL_V2_RAW_SIZE
  * @retval  1 表示已提交通知；0 表示未订阅、MTU 不足或构造失败
  */
uint8_t sp_send_raw(const uint8_t *data, uint8_t len);

#endif
