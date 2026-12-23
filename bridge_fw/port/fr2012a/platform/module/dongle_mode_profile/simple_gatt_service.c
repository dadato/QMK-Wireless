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

uint16_t nb_report = BLE_STACK_TX_BUFFER_CNT;
static uint8_t sp_svc_id;
static uint8_t sp_conidx;
static uint8_t sp_connected;
static uint8_t sp_tx_ccc[2];
static protocol_v2_decoder_t sp_decoder;
static gatt_service_t simple_profile_svc;
static const uint8_t sp_svc_uuid[] = UUID16_ARR(SP_SVC_UUID);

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

void sp_gatt_add_service(void)
{
    protocol_v2_decoder_init(&sp_decoder);
    simple_profile_svc.p_att_tb = simple_profile_att_table;
    simple_profile_svc.att_nb = SP_IDX_NB;
    simple_profile_svc.gatt_msg_handler = sp_gatt_msg_handler;
    sp_svc_id = gatt_add_service(&simple_profile_svc);
}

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
