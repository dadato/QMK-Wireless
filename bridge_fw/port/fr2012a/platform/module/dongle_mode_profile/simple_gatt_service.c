/**
  ******************************************************************************
  * @file    simple_gatt_service.c
  * @author  FreqChip Firmware Team / QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   Dongle 侧 FFF0 透传服务实现。
  *          用自定义 0xFFF0 服务承载 protocol_v2 帧：RX 特征接收主机下行帧，
  *          TX 特征以通知方式上报 ACK、HID 输出、透传数据与主机供电状态。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include <string.h>
#include "gap_api.h"
#include "simple_gatt_service.h"
#include "config.h"
#include "app_config.h"
#include "variable.h"
#include "platform_compat.h"
#include "platform_context.h"
#include "protocol_v2.h"
#include "uart_context.h"
#include "link_controller.h"
#include "ble_hl_error.h"

/* ------------------------------ 服务运行状态 ------------------------------ */

/* 当前可用的通知信用数，初值等于协议栈发送缓冲个数，发一帧减一、完成回调加一。 */
uint16_t nb_report = BLE_STACK_TX_BUFFER_CNT;
static uint8_t sp_svc_id;
static uint8_t sp_conidx;
static uint8_t sp_connected;
static uint8_t sp_tx_ccc[2];
static protocol_v2_decoder_t sp_decoder;
static gatt_service_t simple_profile_svc;
static const uint8_t sp_svc_uuid[] = UUID16_ARR(SP_SVC_UUID);

/* FFF0 服务的属性表：主服务声明、RX 特征（可写）、TX 特征（通知）、TX 的 CCC 描述符。 */
const gatt_attribute_t simple_profile_att_table[SP_IDX_NB] = {
    [SP_IDX_SERVICE] = {
        {UUID_SIZE_2, UUID16_ARR(GATT_PRIMARY_SERVICE_UUID)},
        GATT_PROP_READ, UUID_SIZE_2, (uint8_t *)sp_svc_uuid,
    },
    [SP_IDX_RX_DECLARATION] = {
        {UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ, 0, NULL,
    },
    [SP_IDX_RX_VALUE] = {
        {UUID_SIZE_2, UUID16_ARR(SP_RX_UUID)},
        GATT_PROP_WRITE, PROTOCOL_V2_MAX_FRAME_SIZE, NULL,
    },
    [SP_IDX_TX_DECLARATION] = {
        {UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)},
        GATT_PROP_READ, 0, NULL,
    },
    [SP_IDX_TX_VALUE] = {
        {UUID_SIZE_2, UUID16_ARR(SP_TX_UUID)},
        GATT_PROP_NOTI, PROTOCOL_V2_MAX_FRAME_SIZE, NULL,
    },
    [SP_IDX_TX_CFG] = {
        {UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID)},
        GATT_PROP_READ | GATT_PROP_WRITE, 2, NULL,
    },
};

/**
  * @fn      sp_receive
  * @brief   把主机写入的字节流喂给 protocol_v2 解码器，并按帧类型分发处理。
  * @param   data: 收到的字节流首地址
  * @param   length: 收到的字节数
  * @retval  true 表示全部处理完；false 表示透传数据下发失败
  * @note    ACK 帧交给 usb_config_ack、HID_OUTPUT 帧更新 g_sys.led_status、
  *          RAW 帧转给 UART 侧透传、HOST_POWER 帧交 app_on_host_power。
  */
static bool sp_receive(const uint8_t *data, uint16_t length)
{
    protocol_v2_frame_t frame;
    uint16_t i;

    for (i = 0u; i < length; ++i) {
        if (protocol_v2_decoder_feed(&sp_decoder, data[i], &frame) !=
            PROTOCOL_V2_DECODE_FRAME_READY) {
            continue;
        }
        if (frame.type == PROTOCOL_V2_TYPE_ACK && frame.payload_len == 3u) {
            link_controller_usb_config_ack(&app_get_context()->link, &frame);
        } else if (frame.type == PROTOCOL_V2_TYPE_HID_OUTPUT && frame.payload_len == 1u) {
            g_sys.led_status = frame.payload[0];
        } else if (frame.type == PROTOCOL_V2_TYPE_RAW &&
                   frame.payload_len == PROTOCOL_V2_RAW_SIZE) {
            if (!uart_link_send_raw(&app_get_context()->uart_link,
                                    frame.payload, PROTOCOL_V2_RAW_SIZE)) {
                return false;
            }
        } else if (frame.type == PROTOCOL_V2_TYPE_HOST_POWER &&
                   frame.payload_len == 1u) {
            app_on_host_power(frame.payload[0]);
        }
    }
    return true;
}

/**
  * @fn      sp_gatt_msg_handler
  * @brief   FFF0 服务的 GATT 消息分发：读请求、写请求、链路建立／断开、操作完成。
  * @param   p_msg: 协议栈上报的 GATT 消息
  * @retval  读请求返回读取的字节数；出错返回 ATT_ERR_INSUFF_RESOURCE；其余返回 0
  * @note    CCC 只接受「bit0 置位、其余为 0」的合法写入；
  *          每次链路建立／断开都会清空 CCC 并复位解码器、恢复通知信用。
  */
static uint16_t sp_gatt_msg_handler(gatt_msg_t *p_msg)
{
    switch (p_msg->msg_evt) {
    case GATTC_MSG_READ_REQ:
        if (p_msg->att_idx == SP_IDX_TX_CFG) {
            memcpy(p_msg->param.msg.p_msg_data, sp_tx_ccc, 2u);
            return 2u;
        }
        break;
    case GATTC_MSG_WRITE_REQ:
        if (!sp_connected || p_msg->conn_idx != sp_conidx) {
            break;
        }
        if (p_msg->att_idx == SP_IDX_RX_VALUE) {
            if (!sp_receive(p_msg->param.msg.p_msg_data, p_msg->param.msg.msg_len)) {
                return ATT_ERR_INSUFF_RESOURCE;
            }
        } else if (p_msg->att_idx == SP_IDX_TX_CFG &&
                   p_msg->param.msg.msg_len == 2u &&
                   p_msg->param.msg.p_msg_data[1] == 0u &&
                   p_msg->param.msg.p_msg_data[0] <= 1u) {
            memcpy(sp_tx_ccc, p_msg->param.msg.p_msg_data, 2u);
        }
        break;
    case GATTC_MSG_LINK_CREATE:
        sp_connected = 1u;
        sp_conidx = p_msg->conn_idx;
        memset(sp_tx_ccc, 0, sizeof(sp_tx_ccc));
        protocol_v2_decoder_reset(&sp_decoder);
        nb_report = BLE_STACK_TX_BUFFER_CNT;
        break;
    case GATTC_MSG_LINK_LOST:
        sp_connected = 0u;
        memset(sp_tx_ccc, 0, sizeof(sp_tx_ccc));
        protocol_v2_decoder_reset(&sp_decoder);
        nb_report = BLE_STACK_TX_BUFFER_CNT;
        break;
    case GATTC_MSG_CMP_EVT:
        if (sp_connected && p_msg->conn_idx == sp_conidx &&
            p_msg->param.op.operation == GATT_OP_NOTIFY &&
            nb_report < BLE_STACK_TX_BUFFER_CNT) {
            ++nb_report;
            platform_on_gatt_tx_complete();
        }
        break;
    default:
        break;
    }
    return 0u;
}

/**
  * @fn      sp_gatt_add_service
  * @brief   初始化 protocol_v2 解码器并把 FFF0 服务注册进 GATT。
  * @param   None
  * @retval  None
  * @note    返回的服务 ID 保存在 sp_svc_id，供后续通知使用。
  */
void sp_gatt_add_service(void)
{
    protocol_v2_decoder_init(&sp_decoder);
    simple_profile_svc.p_att_tb = simple_profile_att_table;
    simple_profile_svc.att_nb = SP_IDX_NB;
    simple_profile_svc.gatt_msg_handler = sp_gatt_msg_handler;
    sp_svc_id = gatt_add_service(&simple_profile_svc);
}

/**
  * @fn      dongle_mode_sent_data
  * @brief   通过 TX 特征以通知方式下发一帧 protocol_v2 数据。
  * @param   data: 待发送数据首地址
  * @param   len: 待发送长度，不得超过 PROTOCOL_V2_MAX_FRAME_SIZE
  * @retval  1 表示已提交通知；0 表示条件不满足、被拒绝
  * @note    要求链路在线、CCC 已订阅、仍有通知信用，且 MTU 足够容纳
  *          「帧长 + 3 字节通知头」（至少 47）。
  */
uint8_t dongle_mode_sent_data(const uint8_t *data, uint8_t len)
{
    gatt_ntf_t ntf;

    if (data == NULL || len == 0u || len > PROTOCOL_V2_MAX_FRAME_SIZE ||
        !sp_connected || !gap_get_connect_status(sp_conidx) ||
        sp_tx_ccc[0] != 1u || nb_report == 0u ||
        gatt_get_mtu(sp_conidx) < 47u ||
        len > gatt_get_mtu(sp_conidx) - 3u) {
        return 0u;
    }
    ntf.att_idx = SP_IDX_TX_VALUE;
    ntf.conidx = sp_conidx;
    ntf.svc_id = sp_svc_id;
    ntf.data_len = len;
    ntf.p_data = (uint8_t *)data;
    gatt_notification(ntf);
    --nb_report;
    return 1u;
}

/**
  * @fn      sp_send_raw
  * @brief   把一段 32 字节 VIA 原始报文封装成 RAW 帧，从 TX 特征通知给主机。
  * @param   data: 原始报文字节
  * @param   len: 报文长度，必须等于 PROTOCOL_V2_RAW_SIZE
  * @retval  1 表示已提交通知；0 表示未订阅、MTU 不足或构造失败
  * @note    BLE 模式的 VIA 上行入口：Windows 不会加载厂商 HID 集合
  *          （mshidumdf 只接标准 HID），所以原始报文改由非 HID 的
  *          0xFFF0 服务承载，主机侧用普通 GATT 订阅即可收到。
  */
uint8_t sp_send_raw(const uint8_t *data, uint8_t len)
{
    protocol_v2_frame_t frame;
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];
    uint16_t total;
    static uint8_t seq;

    if (!protocol_v2_build_raw(seq, data, len, &frame)) {
        return 0u;
    }
    total = protocol_v2_encode(&frame, raw, sizeof(raw));
    if (total == 0u) {
        return 0u;
    }
    if (dongle_mode_sent_data(raw, (uint8_t)total) == 0u) {
        return 0u;
    }
    ++seq;
    return 1u;
}
