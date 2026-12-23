/**
  ******************************************************************************
  * @file    hid_service.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   HID over GATT（HOGP）服务实现。
  *          注册 HID Information、Control Point、Report Map、Report、Protocol Mode
  *          等属性，并负责各类 HID 报告的 GATT 通知与 CCC 订阅状态持久化。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  * 原始版本版权信息：Copyright (c) 2019, Freqchip，All rights reserved.
  *
  ******************************************************************************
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
/* 并发链路槽位数：按链路索引保存的 CCC 等表都以此为上界。 */
#define CFG_CON                     20

/*
 * CONSTANTS (常量定义)
 */
/* HID 服务的 16 位 UUID（0x1812）。 */
const uint8_t hid_svc_uuid[] = UUID16_ARR(HID_SERV_UUID);


// HID Information data
/* HID Information 特征值：bcdHID 版本、国家代码与标志位（远程唤醒 + 常态可连接）。 */
const uint8_t hid_info_value[] =
{
    LO_UINT16(0x0111), HI_UINT16(0x0111),             // bcdHID (USB HID version)
    0x00,                                             // bCountryCode
    HID_FLAGS_REMOTE_WAKE | HID_FLAGS_NORMALLY_CONNECTABLE     // Flags
};

/******************************* HID Report Map characteristic defination */
/*
 * Report Map 原始描述符（HID 报告描述符）。
 * 按顺序定义了六个报告：Report ID 1 键盘、2 鼠标、3 多媒体、4 系统、
 * 6 全键无冲键盘；每段内部不再逐项注释，含义见该段上方的中文说明。
 */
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


/* HID 服务的 GATT 服务号，由 gatt_add_service() 返回。 */
uint8_t hid_svc_id = 0;

// HID report information table
/*
 * 报告信息与 CCC 订阅状态。
 * hid_rpt_info 描述各 Feature Report 的 ID 与类型；
 * hid_report_ccc / hid_raw_ccc 按链路保存主机的订阅值；
 * hid_ccc_cache 是这两组 CCC 的持久化镜像，用于绑定重连后恢复订阅。
 */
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
#if ((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)
/* 主机当前选择的 HID 协议：1 = Report Protocol（默认），0 = Boot Protocol。
   本固件只在 Report Protocol 下上报报告，Boot 值仅记录不切换。 */
static uint8_t hid_protocol_mode = 1u;
#endif
/*
 * 第二个 HID 服务（自定义 128 位风格厂商报告）的 Report Map：
 * 单个 32 字节的 Input/Output 报告，用于透传主控下发的原始数据。
 */
static const uint8_t hid_raw_report_map[] = {
    0x06, 0x60, 0xFF, 0x09, 0x61, 0xA1, 0x01,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x75, 0x08, 0x95, 0x20,
    0x09, 0x62, 0x81, 0x02, 0x09, 0x63, 0x91, 0x02, 0xC0,
};
/* 原始报告特征的 Report Reference 描述符内容：报告号 0 + 报告类型。 */
static const uint8_t hid_raw_input_ref[] = {0u, HID_REPORT_TYPE_INPUT};
static const uint8_t hid_raw_output_ref[] = {0u, HID_REPORT_TYPE_OUTPUT};
/* 原始报告服务的属性表下标，顺序必须与下面的属性表一致。 */
enum {
    RAW_SERVICE_IDX, RAW_INFO_DECL_IDX, RAW_INFO_IDX,
    RAW_CONTROL_DECL_IDX, RAW_CONTROL_IDX, RAW_MAP_DECL_IDX, RAW_MAP_IDX,
    RAW_IN_DECL_IDX, RAW_IN_IDX, RAW_IN_REF_IDX, RAW_IN_CCC_IDX,
    RAW_OUT_DECL_IDX, RAW_OUT_IDX, RAW_OUT_REF_IDX, RAW_ATT_NB,
};
/*
 * 原始报告服务的属性表：服务声明 + Information + Control Point + Report Map
 * + Input/Output 报告及其 Report Reference 与 CCC 描述符。
 * 表中 32 字节报告的值缓冲区在运行期由 GATT 层按长度分配，故初值为 NULL。
 */
static const gatt_attribute_t hid_raw_att_table[RAW_ATT_NB] = {
    [RAW_SERVICE_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_PRIMARY_SERVICE_UUID)}, GATT_PROP_READ, UUID_SIZE_2, (uint8_t *)hid_svc_uuid},
    [RAW_INFO_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_INFO_IDX] = {{UUID_SIZE_2, UUID16_ARR(HID_INFORMATION_UUID)}, GATT_PROP_READ, sizeof(hid_info_value), (uint8_t *)hid_info_value},
    [RAW_CONTROL_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_CONTROL_IDX] = {{UUID_SIZE_2, UUID16_ARR(HID_CTRL_PT_UUID)}, GATT_PROP_WRITE, 1, NULL},
    [RAW_MAP_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    [RAW_MAP_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_MAP_UUID)}, GATT_PROP_READ, sizeof(hid_raw_report_map), (uint8_t *)hid_raw_report_map},
    [RAW_IN_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    /* Input/Output 报告不声明 AUTHEN，与 CH58x 参考实现
       （hidReportRawInProps/hidReportRawOutProps）保持一致：
       BLE 链路本身在绑定后即加密，额外要求认证只会让主机在加密刷新
       窗口里的写/订阅被拒。 */
    [RAW_IN_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_UUID)}, GATT_PROP_READ | GATT_PROP_NOTI, HID_RAW_REPORT_SIZE, NULL},
    [RAW_IN_REF_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID)}, GATT_PROP_READ, 2, (uint8_t *)hid_raw_input_ref},
    [RAW_IN_CCC_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID)}, GATT_PROP_READ | GATT_PROP_WRITE, 2, NULL},
    [RAW_OUT_DECL_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID)}, GATT_PROP_READ, 0, NULL},
    /* Output 报告按 CH58x 参考实现声明 READ|WRITE（该 SDK 里 write 位同时覆盖
       Write Request 与 Write Command），主机两种写方式都能落地。 */
    [RAW_OUT_IDX] = {{UUID_SIZE_2, UUID16_ARR(REPORT_UUID)}, GATT_PROP_READ | GATT_PROP_WRITE, HID_RAW_REPORT_SIZE, NULL},
    [RAW_OUT_REF_IDX] = {{UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID)}, GATT_PROP_READ, 2, (uint8_t *)hid_raw_output_ref},
};

/**
  * @fn      hid_ccc_now_ms
  * @brief   读取当前毫秒 tick，供 CCC 持久化防抖使用。
  * @param   None
  * @retval  当前 ms 计数；HAL 不可用时返回 0
  */
static uint32_t hid_ccc_now_ms(void)
{
    system_context_t *ctx = app_get_context();
    if (ctx != NULL && ctx->hal.system != NULL &&
        ctx->hal.system->get_tick_ms != NULL) {
        return ctx->hal.system->get_tick_ms();
    }
    return 0u;
}

/**
  * @fn      hid_ccc_cache_from_link
  * @brief   把指定链路的 CCC 订阅值拷贝进待持久化缓存。
  * @param   conidx: 链路索引，须小于 CFG_CON
  * @retval  None
  */
static void hid_ccc_cache_from_link(uint8_t conidx)
{
    memcpy(hid_ccc_cache, hid_report_ccc[conidx], HID_CCC_REPORT_BYTES);
    memcpy(hid_ccc_cache + HID_CCC_REPORT_BYTES, hid_raw_ccc[conidx], 2u);
}

/**
  * @fn      hid_ccc_cache_to_link
  * @brief   把持久化缓存里的 CCC 订阅值恢复到指定链路。
  * @param   conidx: 链路索引，须小于 CFG_CON
  * @retval  None
  * @note    绑定重连时主机会沿用上次的订阅而不重写 CCCD，
  *          因此在 GATTC_MSG_LINK_CREATE 时调用。
  */
static void hid_ccc_cache_to_link(uint8_t conidx)
{
    memcpy(hid_report_ccc[conidx], hid_ccc_cache, HID_CCC_REPORT_BYTES);
    memcpy(hid_raw_ccc[conidx], hid_ccc_cache + HID_CCC_REPORT_BYTES, 2u);
}

/**
  * @fn      hid_ccc_mark_dirty
  * @brief   标记 CCC 订阅值已变化，并记录本次变化的时间戳。
  * @param   None
  * @retval  None
  * @note    标记成功后由 hid_gatt_ccc_sync() 做 200ms 防抖再落盘。
  */
static void hid_ccc_mark_dirty(void)
{
    hid_ccc_dirty = true;
    hid_ccc_force_save = false;
    hid_ccc_dirty_ms = hid_ccc_now_ms();
}

/**
  * @fn      hid_gatt_ccc_sync
  * @brief   把变化后的 CCC 订阅状态写入 Flash（带 200ms 防抖）。
  * @param   None
  * @retval  None
  * @note    由应用主循环周期性调用；写入失败时保留脏标志，下一轮重试。
  */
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

/**
  * @fn      hid_raw_msg_handler
  * @brief   原始报告服务的 GATT 消息处理：读写 32 字节透传报告并维护其 CCC。
  * @param   p_msg: GATT 层上报的消息
  * @retval  读取时返回填入的字节数；写失败返回 ATT_ERR_INSUFF_RESOURCE；其余返回 0
  * @note    主控写入的 Output 报告会直接转给协议 UART，
  *          因此上下行原始数据不经过 HID 语义解析。
  */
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
        if (p_msg->att_idx == RAW_OUT_IDX) {
            uint8_t n = (uint8_t)p_msg->param.msg.msg_len;
            const uint8_t *payload = data;

            /* 本报告的 Report ID 隐式为 0，HOGP 规定 ATT 值不含 ID 前缀；
               但主机侧可能把 0x00 前缀一并写入（33B），只认 32B 时这类写会被
               静默丢弃。两种长度都接受，剥掉前缀后与 32B 等价。 */
            if (n == HID_RAW_REPORT_SIZE + 1u && payload[0] == 0u) {
                ++payload;
                --n;
            }
            if (n != HID_RAW_REPORT_SIZE) {
                break;
            }
            if (!uart_link_send_raw(&app_get_context()->uart_link, payload,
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
                                            GATT_PROP_READ,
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
                                            GATT_PROP_WRITE, 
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


/**
  * @fn      hid_gatt_op_cmp_handler
  * @brief   GATT 操作完成处理：把 HID 通知完成归还给链路控制器。
  * @param   p_operation: 已完成的操作描述（含操作类型与状态）
  * @retval  None
  * @note    通知成功完成时必须归还一个发送信用，否则拥塞链路的信用池
  *          会被抽干，之后的报告将被永久丢弃。
  */
void hid_gatt_op_cmp_handler(gatt_op_cmp_t *p_operation)
{
    /* Bridge a successful HID notification to the link controller's TX credit
       pool so a congested link cannot permanently drop reports. */
    if (p_operation->operation == GATT_OP_NOTIFY) {
        platform_on_gatt_tx_complete();
    }
}

/**
  * @fn      hid_gatt_msg_handler
  * @brief   HID 服务的 GATT 消息处理：响应 Report Map／Information／
  *          Report Reference 读取，维护 CCC 订阅，并把 LED 输出报告转进旧版全局量。
  * @param   p_msg: GATT 层上报的消息
  * @retval  读取时返回填入的字节数；其余返回 0
  * @note    链路创建时在这里恢复主机上次的 CCC 订阅值。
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
#if ((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)
            else if (p_msg->att_idx == HID_PROTOCOL_MODE_IDX)
            {
                /* HOGP 要求该特征存在且可读，默认 Report Protocol。 */
                p_msg->param.msg.p_msg_data[0] = hid_protocol_mode;
                return 1u;
            }
#endif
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
#if ((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)
            if (p_msg->att_idx == HID_PROTOCOL_MODE_IDX)
            {
                /* 本固件只支持 Report Protocol：Protocol Mode 必须恒为 1。
                   主机写 0（Boot）时不能真的切换，否则主机会按 Boot 语义收发，
                   vendor 报告（0xFF60）将不再下发。这里直接忽略写入。 */
                break;
            }
#endif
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
/**
  * @fn      hid_service_enable
  * @brief   旧版接口：链路加密后使能 HID 服务，本实现为空操作。
  * @param   conidx: 链路索引（当前未使用）
  * @retval  None
  */
void hid_service_enable(uint8_t conidx)
{
    (void)conidx;
    //os_task_process_saved_msg(gatt_get_task_no_from_prf_id(hid_svc_id));
}

/**
  * @fn      hid_gatt_report_notify
  * @brief   发送一条 HID 报告通知（按键、鼠标、多媒体等）。
  * @param   conidx: 目标链路索引，须小于 CFG_CON
  * @param   rpt_info_id: 报告索引；HID_RAW_LOGICAL_REPORT_ID 表示原始透传报告
  * @param   p_data: 报告数据首地址
  * @param   len: 报告长度
  * @retval  true 表示已提交给协议栈；false 表示链路未连接、未订阅或长度非法
  * @note    发送前会校验 MTU 余量（len 不得超过 MTU-3）与主机 CCC 订阅状态。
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

/**
  * @fn      hid_gatt_reset_ccc
  * @brief   清空全部链路的 HID CCC 订阅状态，并把空订阅写回 Flash。
  * @param   None
  * @retval  None
  * @note    仅在清理绑定信息时调用；普通断链不得调用，
  *          因为绑定重连时主机会沿用上次的 CCC 而不重写 CCCD。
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

/**
  * @fn      hid_gatt_add_service
  * @brief   把 HID 服务添加到 ATT 数据库：先装载 Flash 里的 CCC 缓存，
  *          再填写报告信息表，最后注册标准 HID 服务与原始报告服务。
  * @param   None
  * @retval  None
  */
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





