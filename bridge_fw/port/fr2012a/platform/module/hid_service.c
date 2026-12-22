/**
 * Copyright (c) 2019, Freqchip
 *
 * All rights reserved.
 *
 *
 */

/*
 * INCLUDES (包含头文件)
 */
#include <stdio.h>
#include <string.h>
#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "sys_utils.h"
#include "os_task.h"
#include "variable.h"
#include "hid_service.h"
#include "platform_compat.h"
#include "platform_context.h"
#include "uart_context.h"
#include "bond_store.h"
#include "ble_hl_error.h"


/*
 * MACROS (宏定义)
 */
#define CFG_CON                     20

/*
 * CONSTANTS (常量定义)
 */
const uint8_t hid_svc_uuid[] = UUID16_ARR(HID_SERV_UUID);


// HID Information data
const uint8_t hid_info_value[] =
{
    LO_UINT16(0x0111), HI_UINT16(0x0111),             // bcdHID (USB HID version)
    0x00,                                             // bCountryCode
    HID_FLAGS_REMOTE_WAKE | HID_FLAGS_NORMALLY_CONNECTABLE     // Flags
};

/******************************* HID Report Map characteristic defination */
static const uint8_t hid_report_map[] = {
    /* 键盘：修饰键、保留字节、六键与 LED 输出。 */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x03,
    0x19, 0x00, 0x2A, 0xFF, 0x00, 0x15, 0x00, 0x26, 0xFF, 0x00,
    0x75, 0x08, 0x95, 0x06, 0x81, 0x00,
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, 0x05, 0x91, 0x02,
    0x75, 0x03, 0x95, 0x01, 0x91, 0x03, 0xC0,
    /* 鼠标：按键、八位 X/Y 与滚轮。 */
    0x05, 0x01, 0x09, 0x02, 0xA1, 0x01, 0x85, 0x02,
    0x09, 0x01, 0xA1, 0x00, 0x05, 0x09, 0x19, 0x01, 0x29, 0x08,
    0x15, 0x00, 0x25, 0x01, 0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x38,
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x03, 0x81, 0x06,
    0xC0, 0xC0,
    /* 多媒体：十六位用途。 */
    0x05, 0x0C, 0x09, 0x01, 0xA1, 0x01, 0x85, 0x03,
    0x15, 0x00, 0x26, 0xFF, 0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03,
    0x75, 0x10, 0x95, 0x01, 0x81, 0x00, 0xC0,
    /* 系统：八位用途数组，零表示释放。 */
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x04,
    0x15, 0x00, 0x26, 0x83, 0x00, 0x19, 0x81, 0x29, 0x83,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x00, 0xC0,
    /* 全键无冲：修饰键与 240 位按键。 */
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x06,
    0x05, 0x07, 0x15, 0x00, 0x25, 0x01, 0x19, 0xE0, 0x29, 0xE7,
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,
    0x19, 0x00, 0x29, 0xEF, 0x95, 0xF0, 0x81, 0x02, 0xC0,
};
/******************************* External Report Reference defination */
// External Report Reference Descriptor UUID
const uint8_t ext_report_ref_uuid[] = UUID16_ARR(0x00);


uint8_t hid_svc_id = 0;

// HID report information table
static hid_report_ref_t  hid_rpt_info[HID_NUM_REPORTS];
static bool hid_link_ntf_enable[CFG_CON] = {0};
static uint8_t hid_report_ccc[CFG_CON][HID_NUM_REPORTS][2];
static uint8_t hid_raw_ccc[CFG_CON][2];
#define HID_CCC_REPORT_BYTES (HID_NUM_REPORTS * 2u)
static uint8_t hid_ccc_cache[BOND_STORE_HID_CCC_LEN];
static bool hid_ccc_dirty;
static bool hid_ccc_force_save;
static uint32_t hid_ccc_dirty_ms;
static uint8_t hid_raw_svc_id;
static gatt_service_t hid_raw_svc;
static const uint8_t hid_raw_report_map[] = {
    0x06, 0x60, 0xFF, 0x09, 0x61, 0xA1, 0x01,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x20,
    0x09, 0x62, 0x81, 0x02, 0x09, 0x63, 0x91, 0x02, 0xC0,
};
static const uint8_t hid_raw_input_ref[] = {0u, HID_REPORT_TYPE_INPUT};
static const uint8_t hid_raw_output_ref[] = {0u, HID_REPORT_TYPE_OUTPUT};
enum {
    RAW_SERVICE_IDX, RAW_INFO_DECL_IDX, RAW_INFO_IDX,
    RAW_CONTROL_DECL_IDX, RAW_CONTROL_IDX, RAW_MAP_DECL_IDX, RAW_MAP_IDX,
    RAW_IN_DECL_IDX, RAW_IN_IDX, RAW_IN_REF_IDX, RAW_IN_CCC_IDX,
    RAW_OUT_DECL_IDX, RAW_OUT_IDX, RAW_OUT_REF_IDX, RAW_ATT_NB,
};
static const gatt_attribute_t hid_raw_att_table[RAW_ATT_NB] = {
    [RAW_SERVICE_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_PRIMARY_SERVICE_UUID)}, GATT_PROP_READ, UUID_SIZE_2, (uint8_t *)hid_svc_uuid},
    [RAW_INFO_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_INFO_IDX] = {{UUID_SIZE_2, UUID16_ARR(HID_INFORMATION_UUID)}, GATT_PROP_READ, sizeof(hid_info_value), (uint8_t *)hid_info_value},
    [RAW_CONTROL_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_CONTROL_IDX] = {{UUID_SIZE_2, UUID16_ARR(HID_CTRL_PT_UUID)}, GATT_PROP_WRITE | GATT_PROP_AUTHEN, 1, NULL},
    [RAW_MAP_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_MAP_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_MAP_UUID)}, GATT_PROP_READ, sizeof(hid_raw_report_map), (uint8_t *)hid_raw_report_map},
    [RAW_IN_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_IN_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_UUID)}, GATT_PROP_READ | GATT_PROP_NOTI | GATT_PROP_AUTHEN, HID_RAW_REPORT_SIZE, NULL},
    [RAW_IN_REF_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID)}, GATT_PROP_READ, 2, (uint8_t *)hid_raw_input_ref},
    [RAW_IN_CCC_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID)}, GATT_PROP_READ | GATT_PROP_WRITE, 2, NULL},
    [RAW_OUT_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_OUT_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_UUID)}, GATT_PROP_READ | GATT_PROP_WRITE | GATT_PROP_AUTHEN, HID_RAW_REPORT_SIZE, NULL},
    [RAW_OUT_REF_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID)}, GATT_PROP_READ, 2, (uint8_t *)hid_raw_output_ref},
};

static uint32_t hid_ccc_now_ms(void)
{
    system_context_t *ctx = app_get_context();
    if (ctx != NULL && ctx->hal.system != NULL &&
        ctx->hal.system->get_tick_ms != NULL) {
        return ctx->hal.system->get_tick_ms();
    }
    return 0u;
}

static void hid_ccc_cache_from_link(uint8_t conidx)
{
    memcpy(hid_ccc_cache, hid_report_ccc[conidx], HID_CCC_REPORT_BYTES);
    memcpy(hid_ccc_cache + HID_CCC_REPORT_BYTES, hid_raw_ccc[conidx], 2u);
}

static void hid_ccc_cache_to_link(uint8_t conidx)
{
    memcpy(hid_report_ccc[conidx], hid_ccc_cache, HID_CCC_REPORT_BYTES);
    memcpy(hid_raw_ccc[conidx], hid_ccc_cache + HID_CCC_REPORT_BYTES, 2u);
}

static void hid_ccc_mark_dirty(void)
{
    hid_ccc_dirty = true;
    hid_ccc_force_save = false;
    hid_ccc_dirty_ms = hid_ccc_now_ms();
}

void hid_gatt_ccc_sync(void)
{
    uint32_t now_ms;

    if (!hid_ccc_dirty) {
        return;
    }
    now_ms = hid_ccc_now_ms();
    if (!hid_ccc_force_save &&
        (uint32_t)(now_ms - hid_ccc_dirty_ms) < 200u) {
        return;
    }
    if (bond_store_save_hid_ccc(hid_ccc_cache)) {
        hid_ccc_dirty = false;
        hid_ccc_force_save = false;
    } else {
        hid_ccc_dirty_ms = now_ms;
    }
}

static uint16_t hid_raw_msg_handler(gatt_msg_t *p_msg)
{
    uint8_t conidx = p_msg->conn_idx;
    uint8_t *data = p_msg->param.msg.p_msg_data;

    if (conidx >= CFG_CON) {
        return 0u;
    }
    switch (p_msg->msg_evt) {
    case GATTC_MSG_READ_REQ:
        if (p_msg->att_idx == RAW_IN_CCC_IDX) {
            memcpy(data, hid_raw_ccc[conidx], 2u);
            return 2u;
        }
        if (p_msg->att_idx == RAW_IN_IDX || p_msg->att_idx == RAW_OUT_IDX) {
            memset(data, 0, HID_RAW_REPORT_SIZE);
            return HID_RAW_REPORT_SIZE;
        }
        break;
    case GATTC_MSG_WRITE_REQ:
        if (p_msg->att_idx == RAW_OUT_IDX &&
            p_msg->param.msg.msg_len == HID_RAW_REPORT_SIZE) {
            if (!uart_link_send_raw(&app_get_context()->uart_link, data,
                                    HID_RAW_REPORT_SIZE)) {
                return ATT_ERR_INSUFF_RESOURCE;
            }
        } else if (p_msg->att_idx == RAW_IN_CCC_IDX &&
                   p_msg->param.msg.msg_len == 2u && data[0] <= 1u && data[1] == 0u) {
            if (memcmp(hid_raw_ccc[conidx], data, 2u) != 0) {
                memcpy(hid_raw_ccc[conidx], data, 2u);
                hid_ccc_cache_from_link(conidx);
                hid_ccc_mark_dirty();
            }
        }
        break;
    case GATTC_MSG_LINK_CREATE:
        hid_ccc_cache_to_link(conidx);
        break;
    case GATTC_MSG_LINK_LOST:
        /* 绑定重连时主机会沿用上次的 CCC 订阅，不重新写 CCCD，
           因此订阅状态必须跨链路保留，仅清理绑定时重置。 */
        break;
    case GATTC_MSG_CMP_EVT:
        if (p_msg->param.op.operation == GATT_OP_NOTIFY) {
            platform_on_gatt_tx_complete();
        }
        break;
    default:
        break;
    }
    return 0u;
}
/*
 * TYPEDEFS (类型定义)
 */


/*
 * EXTERNAL VARIABLES (外部变量)
 */

/*
 * GLOBAL VARIABLES (全局变量)
 */


/*
 * LOCAL VARIABLES (本地变量)
 */

/*********************************************************************
 * Profile Attributes - Table
 * 每一项都是一个attribute的定义。
 * 第一个attribute为Service 的的定义。
 * 每一个特征值(characteristic)的定义，都至少包含三个attribute的定义；
 * 1. 特征值声明(Characteristic Declaration)
 * 2. 特征值的值(Characteristic value)
 * 3. 特征值描述符(Characteristic description)
 * 如果有notification 或者indication 的功能，则会包含四个attribute的定义，除了前面定义的三个，还会有一个特征值客户端配置(client characteristic configuration)。
 *
 */
const gatt_attribute_t hid_profile_att_table[] =
{
    [HID_SERVICE_IDX]               =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_PRIMARY_SERVICE_UUID) },
                                            GATT_PROP_READ, 
                                            UUID_SIZE_2, 
                                            (uint8_t *)hid_svc_uuid,
                                        },

#if ((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)
    //[HID_INCLUDED_SERVICE_IDX]      =   { 
    //                                        { UUID_SIZE_2, UUID16_ARR(GATT_INCLUDE_UUID) },
    //                                        GATT_PROP_READ,
    //                                        0,
    //                                        NULL,
    //                                    },
#endif //((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)

    [HID_INFO_DECL_IDX]             =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ,
                                            0, 
                                            NULL,
                                        },
    
    [HID_INFO_IDX]                  =   { 
                                            { UUID_SIZE_2, UUID16_ARR(HID_INFORMATION_UUID) },
                                            GATT_PROP_READ | GATT_PROP_AUTHEN,     //GATT_PROP_AUTHEN
                                            sizeof(hid_info_value), 
                                            NULL,
                                        },


    // HID Control Point characteristic declaration
    [HID_CONTROL_POINT_DECL_IDX]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ, 
                                            0,
                                            NULL,
                                        },
                                        
    // HID Control Point characteristic value
    [HID_CONTROL_POINT_IDX]         =   { 
                                            { UUID_SIZE_2, UUID16_ARR(HID_CTRL_PT_UUID) },
                                            GATT_PROP_WRITE | GATT_PROP_AUTHEN, 
                                            sizeof(uint8_t), 
                                            NULL,
                                        },

    // HID Report Map characteristic declaration
    [HID_REPORT_MAP_DECL_IDX]       =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ, 
                                            0, 
                                            NULL,
                                        },

    // HID Report Map characteristic
    [HID_REPORT_MAP_IDX]            =   { 
                                            { UUID_SIZE_2, UUID16_ARR(REPORT_MAP_UUID) },
                                            GATT_PROP_READ,  
                                            512, 
                                            NULL,
                                        },

#if ((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)
    // Report Map Characteristic - External Report Reference Descriptor
    [HID_REPORT_MAP_EXT_REP_REF]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_EXT_REPORT_REF_UUID) },
                                            GATT_PROP_WRITE, 
                                            sizeof(ext_report_ref_uuid), 
                                            (uint8_t *)ext_report_ref_uuid,
                                        },
#endif //((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)

#if ((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)
    // HID Protocol Mode characteristic declaration
    [HID_PROTOCOL_MODE_DECL_IDX]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ, 
                                            0,
                                            NULL,
                                        },
                                        
    // HID Protocol Mode characteristic
    [HID_PROTOCOL_MODE_IDX]         =   { 
                                            { UUID_SIZE_2, UUID16_ARR(PROTOCOL_MODE_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE, 
                                            sizeof(uint8_t),
                                            NULL,
                                        },
#endif //((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)

#if ((HID_DEV & HID_DEV_KEYBOARD) == HID_DEV_KEYBOARD)
    // HID Boot Keyboard Input Report declaration
    [HID_BOOT_KEY_IN_DECL_IDX]      =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ,
                                            0,
                                            NULL,
                                        },
    // HID Boot Keyboard Input Report
    [HID_BOOT_KEY_IN_IDX]           =   { 
                                            { UUID_SIZE_2, UUID16_ARR(BOOT_KEY_INPUT_UUID) },
                                            GATT_PROP_READ | GATT_PROP_NOTI,
                                            8,
                                            NULL,
                                        },
    // HID Report characteristic, key input client characteristic configuration
    [HID_BOOT_KEY_IN_CCCD_IDX]      =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE,
                                            0,
                                            NULL,
                                        },

    // HID Boot Keyboard Output Report declaration
    [HID_BOOT_KEY_OUT_DECL_IDX]     =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ,
                                            0,
                                            NULL,
                                        },
                                        
    // HID Boot Keyboard Output Report
    [HID_BOOT_KEY_OUT_IDX]          =   { 
                                            { UUID_SIZE_2, UUID16_ARR(BOOT_KEY_OUTPUT_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE,
                                            8,
                                            NULL,
                                        },
#endif //((HID_DEV & HID_DEV_KEYBOARD) == HID_DEV_KEYBOARD)

#if ((HID_DEV & HID_DEV_MOUSE) == HID_DEV_MOUSE)
    // HID Boot Mouse Input Report declaration
    [HID_BOOT_MOUSE_IN_DECL_IDX]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ,
                                            0,
                                            NULL,
                                        },
                                        
    // HID Boot Mouse Input Report
    [HID_BOOT_MOUSE_IN_IDX]         =   { 
                                            { UUID_SIZE_2, UUID16_ARR(BOOT_MOUSE_INPUT_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE | GATT_PROP_NOTI,
                                            8,
                                            NULL,
                                        },
                                        
    // HID Report characteristic, key input client characteristic configuration
    [HID_BOOT_MOUSE_IN_CCCD_IDX]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE,
                                            0,
                                            NULL,
                                        },
#endif // ((HID_DEV & HID_DEV_MOUSE) == HID_DEV_MOUSE)

// HID Feature Report No 0
    [HID_FEATURE_DECL_IDX]          =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                            GATT_PROP_READ, 
                                            0,
                                            NULL,
                                        },
                                        
    [HID_FEATURE_IDX]               =   { 
                                            { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                            GATT_PROP_READ | GATT_PROP_NOTI,
                                            60,
                                            NULL,
                                        },
                                        
    [HID_REPORT_REF_FEATURE_IDX]    =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                            GATT_PROP_READ,
                                            sizeof(hid_report_ref_t), 
                                            NULL,
                                        },
                                        
    [HID_FEATURE_CCCD_IDX]          =   { 
                                            { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                            GATT_PROP_READ | GATT_PROP_WRITE, 
                                            0, 
                                            NULL,
                                        },

    // HID Feature Report No 1
    [HID_FEATURE_DECL_IDX + 4 * 1]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                                    GATT_PROP_READ, 
                                                    0,
                                                    NULL,
                                                },
                                        
    [HID_FEATURE_IDX + 4 * 1]               =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE,
                                                    60,
                                                    NULL,
                                                },
                                        
    [HID_REPORT_REF_FEATURE_IDX + 4 * 1]    =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t), 
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_CCCD_IDX + 4 * 1]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE, 
                                                    0, 
                                                    NULL,
                                                },

    // HID Feature Report No 2
    [HID_FEATURE_DECL_IDX + 4 * 2]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                                    GATT_PROP_READ, 
                                                    0,
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_IDX + 4 * 2]               =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_NOTI,
                                                    60,
                                                    NULL,
                                                },
                                                
    [HID_REPORT_REF_FEATURE_IDX + 4 * 2]    =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t), 
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_CCCD_IDX + 4 * 2]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE, 
                                                    0, 
                                                    NULL,
                                                },

    // HID Feature Report No 3
    [HID_FEATURE_DECL_IDX + 4 * 3]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                                    GATT_PROP_READ, 
                                                    0,
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_IDX + 4 * 3]               =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_NOTI,
                                                    60,
                                                    NULL,
                                                },
                                                
    [HID_REPORT_REF_FEATURE_IDX + 4 * 3]    =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t), 
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_CCCD_IDX + 4 * 3]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE, 
                                                    0, 
                                                    NULL,
                                                },
	
    // HID Feature Report No 4
    [HID_FEATURE_DECL_IDX + 4 * 4]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                                    GATT_PROP_READ, 
                                                    0,
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_IDX + 4 * 4]               =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_NOTI,
                                                    60,
                                                    NULL,
                                                },
                                                
    [HID_REPORT_REF_FEATURE_IDX + 4 * 4]    =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t), 
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_CCCD_IDX + 4 * 4]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE, 
                                                    0, 
                                                    NULL,
                                                },		
    // HID Feature Report No 5
    [HID_FEATURE_DECL_IDX + 4 * 5]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) },
                                                    GATT_PROP_READ, 
                                                    0,
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_IDX + 4 * 5]               =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_NOTI,
                                                    60,
                                                    NULL,
                                                },
                                                
    [HID_REPORT_REF_FEATURE_IDX + 4 * 5]    =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t), 
                                                    NULL,
                                                },
                                                
    [HID_FEATURE_CCCD_IDX + 4 * 5]          =   { 
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE, 
                                                    0, 
                                                    NULL,
                                                },	
												
};


/*********************************************************************
 * @fn      hid_gatt_op_cmp_handler
 *
 * @brief   Gatt operation complete handler.
 *
 *
 * @param   p_operation  - operation that has compeleted
 *
 * @return  none.
 */
void hid_gatt_op_cmp_handler(gatt_op_cmp_t *p_operation)
{
    /* Bridge a successful HID notification to the link controller's TX credit
       pool so a congested link cannot permanently drop reports. */
    if (p_operation->operation == GATT_OP_NOTIFY) {
        platform_on_gatt_tx_complete();
    }
}

/*********************************************************************
 * @fn      hid_gatt_msg_handler
 *
 * @brief   HID gatt message handler.
 *
 *
 * @param   p_msg  - messages from GATT layer.
 *
 * @return  none.
 */
static uint16_t hid_gatt_msg_handler(gatt_msg_t *p_msg)
{
    if (p_msg->conn_idx >= CFG_CON) {
        return 0u;
    }
    switch(p_msg->msg_evt)
    {
        case GATTC_MSG_READ_REQ:
            //if(hid_link_enable[p_msg->conn_idx] == false)
               // return 0xffff;  //save this msg
                
            if(p_msg->att_idx == HID_REPORT_MAP_IDX)
            {
                co_printf("report_map request:%d\r\n",sizeof(hid_report_map));
                memcpy(p_msg->param.msg.p_msg_data, hid_report_map, sizeof(hid_report_map));
                return sizeof(hid_report_map);
            }
            else if (p_msg->att_idx == HID_INFO_IDX)
            {
                co_printf("hid info request\r\n");
                memcpy(p_msg->param.msg.p_msg_data, hid_info_value, sizeof(hid_info_value));
                return sizeof(hid_info_value);
            }
            else
            {
                for(uint8_t idx=0; idx<HID_NUM_REPORTS; idx++)
                {
                    if (p_msg->att_idx == HID_FEATURE_CCCD_IDX + 4u * idx) {
                        memcpy(p_msg->param.msg.p_msg_data,
                               hid_report_ccc[p_msg->conn_idx][idx], 2u);
                        return 2u;
                    }
                    if(p_msg->att_idx == HID_REPORT_REF_FEATURE_IDX + 4 * idx)
                    {
                        co_printf("report_ref[%d] request\r\n",idx);
                        memcpy(p_msg->param.msg.p_msg_data, (uint8_t *)&hid_rpt_info[idx], sizeof(hid_report_ref_t));
                        return sizeof(hid_report_ref_t);
                    }
                }
            }
            break;

        case GATTC_MSG_WRITE_REQ:
            //if(hid_link_enable[p_msg->conn_idx] == false)
                //return 0xffff;  //save this msg
//co_printf("boot_key_ntf_enable:");
            if(p_msg->att_idx == HID_BOOT_KEY_IN_CCCD_IDX)
            {
//                co_printf("boot_key_ntf_enable:");
//                show_reg(p_msg->param.msg.p_msg_data,p_msg->param.msg.msg_len,1);
            }
            else if ((p_msg->att_idx == HID_FEATURE_IDX + 4 * 1 ||
                      p_msg->att_idx == HID_BOOT_KEY_OUT_IDX) &&
                     p_msg->param.msg.msg_len == 1u)
            {
                co_printf("write report_id 1:");
                show_reg(p_msg->param.msg.p_msg_data,p_msg->param.msg.msg_len,1);
                uint8_t *data = p_msg->param.msg.p_msg_data;
				g_sys.led_status = data[0];
//                if(data[0] & (1<<0))//状态灯
//                    co_printf("num_lock on\r\n");
//                else
//                    co_printf("num_lock off\r\n");
//                if (data[0] & (1<<1))
//                    co_printf("caps_lock on\r\n");
//                else
//                    co_printf("caps_lock off\r\n");
                //hid_link_ntf_enable[p_msg->conn_idx] = true;
            }
            else
            {
                for(uint8_t idx=0; idx<HID_NUM_REPORTS; idx++)
                {
                    if(p_msg->att_idx == HID_FEATURE_CCCD_IDX + 4 * idx)
                    {	
                        if (p_msg->param.msg.msg_len == 2u &&
                            p_msg->param.msg.p_msg_data[0] <= 1u &&
                            p_msg->param.msg.p_msg_data[1] == 0u &&
                            memcmp(hid_report_ccc[p_msg->conn_idx][idx],
                                   p_msg->param.msg.p_msg_data, 2u) != 0) {
                            memcpy(hid_report_ccc[p_msg->conn_idx][idx],
                                   p_msg->param.msg.p_msg_data, 2u);
                            hid_ccc_cache_from_link(p_msg->conn_idx);
                            hid_ccc_mark_dirty();
                        }
                    }
//                    if(idx == 2)
//                        hid_link_ntf_enable[p_msg->conn_idx] = true;
                }
            }
            break;

        case GATTC_MSG_CMP_EVT:
            hid_gatt_op_cmp_handler((gatt_op_cmp_t*)&(p_msg->param.op));
            break;
        case GATTC_MSG_LINK_CREATE:
            //co_printf("link[%d] create\r\n",p_msg->conn_idx);
            hid_link_ntf_enable[p_msg->conn_idx] = true;
            /* 绑定重连/重启后恢复主机上次的 CCC 订阅。 */
            hid_ccc_cache_to_link(p_msg->conn_idx);
            break;
        case GATTC_MSG_LINK_LOST:
            //co_printf("link[%d] lost\r\n",p_msg->conn_idx);
            hid_link_ntf_enable[p_msg->conn_idx] = false;
            /* 绑定重连仍沿用原 CCC，等清理绑定再重置。 */
            break;
        default:
            break;
    }
    return 0;
}
void hid_service_enable(uint8_t conidx)
{
    (void)conidx;
    //os_task_process_saved_msg(gatt_get_task_no_from_prf_id(hid_svc_id));
}

/*********************************************************************
 * @fn      hid_gatt_report_notify
 *
 * @brief   Send HID notification, keys, mouse values, etc.
 *
 *
 * @param   rpt_info_id - report idx of the hid_rpt_info array.
 *          len         - length of the HID information data.
 *          p_data      - data of the HID information to be sent.
 *
 * @return  none.
 */
//extern uint8_t Connect_Status;
bool hid_gatt_report_notify(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len)
{
    gatt_ntf_t ntf;

    if (conidx >= CFG_CON || p_data == NULL || len == 0u ||
        !gap_get_connect_status(conidx) || !hid_link_ntf_enable[conidx] ||
        len > gatt_get_mtu(conidx) - 3u) {
        return false;
    }
    ntf.conidx = conidx;
    if (rpt_info_id == HID_RAW_LOGICAL_REPORT_ID) {
        if (len != HID_RAW_REPORT_SIZE || hid_raw_ccc[conidx][0] != 1u) {
            return false;
        }
        ntf.svc_id = hid_raw_svc_id;
        ntf.att_idx = RAW_IN_IDX;
    } else {
        if (rpt_info_id >= HID_NUM_REPORTS ||
            hid_report_ccc[conidx][rpt_info_id][0] != 1u) {
            return false;
        }
        ntf.svc_id = hid_svc_id;
        ntf.att_idx = HID_FEATURE_IDX + 4u * rpt_info_id;
    }
    ntf.data_len = len;
    ntf.p_data = p_data;
    gatt_notification(ntf);
    return true;
}

/*********************************************************************
 * @fn      hid_gatt_add_service
 *
 * @brief   Simple Profile add GATT service function.
 *          添加GATT service到ATT的数据库里面。
 *
 * @param   None.
 *
 *
 * @return  None.
 */
void hid_gatt_reset_ccc(void)
{
    memset(hid_report_ccc, 0, sizeof(hid_report_ccc));
    memset(hid_raw_ccc, 0, sizeof(hid_raw_ccc));
    memset(hid_ccc_cache, 0, sizeof(hid_ccc_cache));
    hid_ccc_dirty = false;
    hid_ccc_force_save = false;
    (void)bond_store_save_hid_ccc(hid_ccc_cache);
}

void hid_gatt_add_service(void)
{
    gatt_service_t hid_profie_svc;

    memset(hid_ccc_cache, 0, sizeof(hid_ccc_cache));
    (void)bond_store_load_hid_ccc(hid_ccc_cache);

    hid_profie_svc.p_att_tb = hid_profile_att_table;
    hid_profie_svc.att_nb = HID_ATT_NB;
    hid_profie_svc.gatt_msg_handler = hid_gatt_msg_handler;

//    hid_rpt_info[2].report_id = 2;     //refer to report map, this is Mouse
//    hid_rpt_info[2].report_type = HID_REPORT_TYPE_INPUT;

//    hid_rpt_info[1].report_id = 3;      //refer to report map, this is Cosumer Controller
//    hid_rpt_info[1].report_type = HID_REPORT_TYPE_INPUT;

    hid_rpt_info[0].report_id = 1;      //refer to report map, this is Keyboard input.
    hid_rpt_info[0].report_type = HID_REPORT_TYPE_INPUT;     //att_table, perm must be GATT_PROP_READ | GATT_PROP_NOTI

    hid_rpt_info[1].report_id = 1;      //refer to report map, this is Keyboard output.
    hid_rpt_info[1].report_type = HID_REPORT_TYPE_OUTPUT;   //att_table, perm must be GATT_PROP_READ | GATT_PROP_WRITE

    hid_rpt_info[2].report_id = 2;     //refer to report map, this is Mouse
    hid_rpt_info[2].report_type = HID_REPORT_TYPE_INPUT;	
	
    hid_rpt_info[3].report_id = 3;      //refer to report map, this is Cosumer Controller
    hid_rpt_info[3].report_type = HID_REPORT_TYPE_INPUT;	
	
    hid_rpt_info[4].report_id = 4;      //refer to report map, this is system Controller
    hid_rpt_info[4].report_type = HID_REPORT_TYPE_INPUT;		

    hid_rpt_info[5].report_id = 6;      //refer to report map, this is Keyboard NKEY input.
    hid_rpt_info[5].report_type = HID_REPORT_TYPE_INPUT;


    hid_svc_id = gatt_add_service(&hid_profie_svc);
    hid_raw_svc.p_att_tb = hid_raw_att_table;
    hid_raw_svc.att_nb = RAW_ATT_NB;
    hid_raw_svc.gatt_msg_handler = hid_raw_msg_handler;
    hid_raw_svc_id = gatt_add_service(&hid_raw_svc);
}





