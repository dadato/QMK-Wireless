/**
 * Copyright (c) 2019, Freqchip
 *
 * All rights reserved.
 *
 *
 */

/*
 * 包含头文件：SDK GAP/GATT 与桥类型定义。
 */
#include <stdio.h>
#include <string.h>
#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "sys_utils.h"
#include "os_task.h"

#include "hid_service.h"
#include "bridge_types.h"


/*
 * 宏定义：连接索引数组容量为 20，不代表桥支持 20 条活动链路。
 */
#define CFG_CON                     20

/*
 * HOGP 服务 UUID、HID 版本信息与报表描述符。
 */
const uint8_t hid_svc_uuid[] = UUID16_ARR(HID_SERV_UUID);

// HID Information data
const uint8_t hid_info_value[] =
{
    LO_UINT16(0x0111), HI_UINT16(0x0111),             // bcdHID (USB HID version)
    0x00,                                             // bCountryCode
    HID_FLAGS_REMOTE_WAKE | HID_FLAGS_NORMALLY_CONNECTABLE     // Flags
};

/* HOGP Report Map（GATT 报表值均不含 Report ID）：
 * ID1 鼠标输入 4B：3 个按钮位+5 位填充、X/Y/滚轮各 1B 有符号相对量（-127~127）；
 * ID2 消费输入 2B：单个小端 usage（1~03FF，null state 表示无选择）；
 * ID3 键盘输入 8B：修饰位、保留字节、6 个键码；输出 1B：5 个 LED 位+3 位填充；
 * ID4 系统输入 1B：QMK system usage 低字节（81~83），不是位图。
 * 不含 NKRO 或 Raw HID 描述符；它们若走私有链路，由 F0 封包承载而非本表。 */
static const uint8_t hid_report_map[] =
{
    0x05, 0x01,  // Usage Page (Generic Desktop)
    0x09, 0x02,  // Usage (Mouse)
    0xA1, 0x01,  // Collection (Application)
    0x85, 0x01,  // Report Id (1)
    0x09, 0x01,  //   Usage (Pointer)
    0xA1, 0x00,  //   Collection (Physical)

//rpt id == 1
    0x05, 0x09,  //     Usage Page (Mouse)
    0x19, 0x01,  //     Usage Minimum (01) - Button 1
    0x29, 0x03,  //     Usage Maximum (03) - Button 3
    0x15, 0x00,  //     Logical Minimum (0)
    0x25, 0x01,  //     Logical Maximum (1)
    0x75, 0x01,  //     Report Size (1)
    0x95, 0x03,  //     Report Count (3)
    0x81, 0x02,  //     Input (Data, Variable, Absolute) - Button states

    0x75, 0x05,  //     Report Size (5)
    0x95, 0x01,  //     Report Count (1)
    0x81, 0x01,  //     Input (Constant) - Padding or Reserved bits

    0x05, 0x01,  //     Usage Page (Generic Desktop)
    0x09, 0x30,  //     Usage (X)
    0x09, 0x31,  //     Usage (Y)
    0x09, 0x38,  //     Usage (Wheel)
    0x15, 0x81,  //     Logical Minimum (-127)
    0x25, 0x7F,  //     Logical Maximum (127)
    0x75, 0x08,  //     Report Size (8)
    0x95, 0x03,  //     Report Count (3)
    0x81, 0x06,  //     Input (Data, Variable, Relative) - X & Y wheal  3bytes
    0xC0,        //   End Collection
    0xC0,        // End Collection

//rpt id == 2
    0x05,0x0c,               // Usage Page (Consumer Devices)
    0x09,0x01,               // Usage index(Consumer Control)
    0xa1,0x01,               // Collection (Application)
    0x85,0x02,               //  Report ID (2)
#if 0
    0x15,0x00,         //  Logical Minimum (0)
    0x25,0x01,         //  Logical Maximum (1)
    0x75,0x01,         //  Report Size (1)
    0x95,0x01,         //  Report Count (1)

    0x09,0xcd,        // Usage index(Play/Pause)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x0a, 0x21, 0x02,   //   Usage (OPEN_SEARCHA) 5
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x09,0xb5,        //  Usage (Scan Next Track)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x09,0xb6,        //  Usage (Scan Previous Track)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)

    0x09,0xea,        //  Usage (Volume -)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x09,0xe9,        //  Usage (Volume +)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x0a,0x25,0x02,     //Usage(AC Forward)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
    0x0a,0x24,0x02,   //Usage(AC Back)
    0x81,0x06,              //input(Data,Value,Relative,Bit,Filed)
#else
    0x75,0x10,         //  Report Size (16)
    0x95,0x01,         //  Report Count (1)
    0x15, 0x01,         /*   LOGICAL_MINIMUM */
    0x26, 0xff, 0x03,   /*   LOGICAL_MAXIMUM */
    0x19, 0x01,          /*   USAGE MINIMUM (Consumer control) */
    0x2a, 0xff, 0x03,   /*   USAGE MAXIMUM (Reserved) */
    0x81, 0x60,         /*   INPUT (No preferred state, null state) */
#endif

    0xc0,                           // End Collection

//rpt id == 3
    0x05, 0x01,     // Usage Pg (Generic Desktop)
    0x09, 0x06,     // Usage (Keyboard)
    0xA1, 0x01,     // Collection: (Application)
    0x85, 0x03,     // Report Id (3 for keyboard)
    //
    0x05, 0x07,     // Usage Pg (Key Codes)
    0x19, 0xE0,     // Usage Min (224)
    0x29, 0xE7,     // Usage Max (231)
    0x15, 0x00,     // Log Min (0)
    0x25, 0x01,     // Log Max (1)
    //
    // Modifier byte
    0x75, 0x01,     // Report Size (1)   1 bit * 8
    0x95, 0x08,     // Report Count (8)
    0x81, 0x02,     // Input: (Data, Variable, Absolute)

    // Reserved byte
    0x95, 0x01, // Report Count (1)
    0x75, 0x08, // Report Size (8)
    0x81, 0x01, // Input: (Constant)

    //LED repor
    0x95, 0x05,    //Report Count (5)
    0x75, 0x01,    //Report Size (1)
    0x05, 0x08,    //Usage Pg (LEDs )
    0x19, 0x01,    //Usage Min
    0x29, 0x05,    //Usage Max
    0x91, 0x02,    //Output (Data, Variable, Absolute)
    //3 bit reserved
    0x95, 0x01,    //Report Count (1)
    0x75, 0x03,    //Report Size (3)
    0x91, 0x01,    //Output (Constant)

    // 6 键数组位于裸键盘值 byte2~byte7；前两字节为修饰位与保留位，不带 ID。
    0x95, 0x06,     // Report Count (6)
    0x75, 0x08,     // Report Size (8)
    0x15, 0x00,     // Log Min (0)
    0x25, 0xE7,     // Log Max (237)
    0x05, 0x07,     // Usage Pg (Key Codes) , here is the key page,look usb hid key define
    0x19, 0x00,     // Usage Min (0)
    0x29, 0xE7,     // Usage Max (237)
    0x81, 0x00,     // Input: (Data, Array)
    0xC0,            // End Collection

    /* System报表为QMK report_extra_t.usage低字节，不是位图。 */
    0x05, 0x01, 0x09, 0x80, 0xA1, 0x01, 0x85, 0x04,
    0x15, 0x00, 0x26, 0xFF, 0x00, 0x19, 0x81, 0x29, 0x83,
    0x75, 0x08, 0x95, 0x01, 0x81, 0x60, 0xC0,
};
/******************************* External Report Reference defination */
// External Report Reference Descriptor UUID
const uint8_t ext_report_ref_uuid[] = UUID16_ARR(0x00);


uint8_t hid_svc_id = 0;

/* 桥接钩子：主机写 HOGP Output Report（LED 位图）时上抛给 port 层。
 * leds 为首字节 LED 位图，bit0 Num Lock、bit1 Caps Lock，其余按 Report Map。
 * 强符号由 port/fr2012a/bridge_ble_fr2012a.c 提供；无桥接时为弱空实现。 */
__attribute__((weak)) void bridge_fr_hid_out_report(uint8_t leds)
{
    (void)leds;
}

/* 五个 Reference 槽分别为鼠标/消费/键盘输入/键盘输出/系统输入，ID 为 1/2/3/3/4。
 * CCCD 资格按 [SDK连接索引][Report槽] 独立保存；新建/丢失链路均清除，禁止跨会话沿用。
 * notify_fail 只累计发送前检查失败；registration_result 为 SDK 服务 ID，初值 FF。
 * link_enable 保留 SDK 模板状态，当前 enable 入口不设置它，也不控制通知发送。 */
static hid_report_ref_t  hid_rpt_info[HID_NUM_REPORTS];
static bool hid_link_ntf_enable[CFG_CON][HID_NUM_REPORTS] = {{0}};
static uint32_t hid_notify_fail;
static uint8_t hid_registration_result = 0xFFu;
static bool hid_link_enable[CFG_CON] = {0};
/*
 * 类型定义（报表 Reference 见头文件）。
 */


/*
 * 外部变量预留区。
 */

/*
 * 全局变量预留区。
 */


/*
 * 局部变量预留区。
 */

/*********************************************************************
 * HOGP 本地属性表：每项对应一个 SDK 属性下标，首项为主服务。
 * Information/Control Point 声明认证权限；Report Map、Report/CCCD 按表中权限处理。
 * 公共和可选 Boot 属性之后，每个 Report 槽占 4 项：声明、值、Reference、CCCD。
 * FEATURE 命名沿用模板，实际输入/输出类型看 Reference；LED 输出槽不发通知。
 * Boot 输入 CCCD 在回调中仅打印，Protocol Mode 默认未编入；本桥发送走 Report 值。
 * 属性值声明的最大长度不是应用实际报表长度，实际布局以 Report Map 为准。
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
                                                    GATT_PROP_READ | GATT_PROP_NOTI,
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
                                                    GATT_PROP_READ | GATT_PROP_WRITE,
                                                    60,
                                                    NULL,
                                                },

    [HID_REPORT_REF_FEATURE_IDX + 4 * 3]    =   {
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) },
                                                    GATT_PROP_READ,
                                                    sizeof(hid_report_ref_t),
                                                    NULL,
                                                },

    [HID_FEATURE_DECL_IDX + 4 * 4] = {
        { UUID_SIZE_2, UUID16_ARR(GATT_CHARACTER_UUID) }, GATT_PROP_READ, 0, NULL,
    },
    [HID_FEATURE_IDX + 4 * 4] = {
        { UUID_SIZE_2, UUID16_ARR(REPORT_UUID) }, GATT_PROP_READ | GATT_PROP_NOTI, 1, NULL,
    },
    [HID_REPORT_REF_FEATURE_IDX + 4 * 4] = {
        { UUID_SIZE_2, UUID16_ARR(GATT_REPORT_REF_UUID) }, GATT_PROP_READ, sizeof(hid_report_ref_t), NULL,
    },
    [HID_FEATURE_CCCD_IDX + 4 * 4] = {
        { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) }, GATT_PROP_READ | GATT_PROP_WRITE, 0, NULL,
    },

    [HID_FEATURE_CCCD_IDX + 4 * 3]          =   {
                                                    { UUID_SIZE_2, UUID16_ARR(GATT_CLIENT_CHAR_CFG_UUID) },
                                                    GATT_PROP_READ | GATT_PROP_WRITE,
                                                    0,
                                                    NULL,
                                                },
};


/*********************************************************************
 * @fn      hid_gatt_op_cmp_handler
 *
 * @brief   SDK 操作完成兼容钩子，当前对成功/失败均不推进应用状态。
 *
 *
 * @param   p_operation  - SDK 完成事件，含操作和状态；不表示 HID 空中送达。
 *
 * @return  none.
 */
void hid_gatt_op_cmp_handler(gatt_op_cmp_t *p_operation)
{
    if (p_operation->status == 0)
    {}
}

/*********************************************************************
 * @fn      hid_gatt_msg_handler
 *
 * @brief   按连接索引处理 HOGP 读/写、操作完成及链路生命周期。
 *          读提供 Report Map/Information/Reference；LED 写上抛首字节，
 *          CCCD 写按连接和 Report 槽置 bit0 资格，新建/丢失链路清全部资格。
 *
 *
 * @param   p_msg  - SDK GATT 事件，读请求的数据缓冲由 SDK 提供。
 *
 * @return  读请求返回复制的字节数，其他事件/越界连接返回 0，无延迟保存消息。
 */
static uint16_t hid_gatt_msg_handler(gatt_msg_t *p_msg)
{
    if (p_msg->conn_idx >= CFG_CON) { return 0; }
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

            if(p_msg->att_idx == HID_BOOT_KEY_IN_CCCD_IDX)
            {
                co_printf("boot_key_ntf_enable:");
                show_reg(p_msg->param.msg.p_msg_data,p_msg->param.msg.msg_len,1);
            }
            else if(p_msg->att_idx == HID_FEATURE_IDX + 4 * 3)
            {
                co_printf("write report_id 3:");
                show_reg(p_msg->param.msg.p_msg_data,p_msg->param.msg.msg_len,1);
                uint8_t *data = p_msg->param.msg.p_msg_data;
                if (p_msg->param.msg.msg_len >= 1u) {
                    bridge_fr_hid_out_report(data[0]);
                }
                if (p_msg->param.msg.msg_len == 0u) { break; }
                if(data[0] & (1<<0))
                    co_printf("num_lock on\r\n");
                else
                    co_printf("num_lock off\r\n");
                if (data[0] & (1<<1))
                    co_printf("caps_lock on\r\n");
                else
                    co_printf("caps_lock off\r\n");
                /* Output写入不能替代CCCD订阅。 */
            }
            else
            {
                for(uint8_t idx=0; idx<HID_NUM_REPORTS; idx++)
                {
                    if(p_msg->att_idx == HID_FEATURE_CCCD_IDX + 4 * idx)
                    {
                        co_printf("ntf_enable[%d]:",idx);
                        show_reg(p_msg->param.msg.p_msg_data,p_msg->param.msg.msg_len,1);
                    }
                    if(p_msg->att_idx == HID_FEATURE_CCCD_IDX + 4 * idx &&
                       p_msg->param.msg.msg_len >= 2u) {
                        hid_link_ntf_enable[p_msg->conn_idx][idx] =
                            (p_msg->param.msg.p_msg_data[0] & 1u) != 0u;
                    }
                }
            }
            break;

        case GATTC_MSG_CMP_EVT:
            hid_gatt_op_cmp_handler((gatt_op_cmp_t*)&(p_msg->param.op));
            break;
        case GATTC_MSG_LINK_CREATE:
            //co_printf("link[%d] create\r\n",p_msg->conn_idx);
            memset(hid_link_ntf_enable[p_msg->conn_idx], 0, sizeof(hid_link_ntf_enable[0]));
            break;
        case GATTC_MSG_LINK_LOST:
            //co_printf("link[%d] lost\r\n",p_msg->conn_idx);
            memset(hid_link_ntf_enable[p_msg->conn_idx], 0, sizeof(hid_link_ntf_enable[0]));
            hid_link_enable[p_msg->conn_idx] = false;
            break;
        default:
            break;
    }
    return 0;
}
/* SDK 兼容占位接口：conidx 为连接索引，当前无操作；通知仅由独立 CCCD 控制。 */
void hid_service_enable(uint8_t conidx)
{
    //hid_link_enable[conidx] = true;
    //os_task_process_saved_msg(gatt_get_task_no_from_prf_id(hid_svc_id));
}

/*********************************************************************
 * @fn      hid_gatt_report_send
 *
 * @brief   检查连接/注册/该 Report 的 CCCD 资格后向 SDK 提交通知。
 *          失败累计 notify_fail；不校验 Report Map 长度，也没有 SDK busy/空中完成状态。
 *
 * @param   conidx      - SDK 连接索引，必须小于 20。
 *          rpt_info_id - Reference 表槽 0~4，不是 Report ID。
 *          len         - 报表值字节数，必须非零。
 *          p_data      - 不含 Report ID 的报表值。
 *
 * @return  BRIDGE_ERR_STATE 为任一前置条件不满足，BRIDGE_OK 仅表示提交。
 */
int hid_gatt_report_send(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len)
{
    if (conidx >= CFG_CON || rpt_info_id >= HID_NUM_REPORTS ||
        p_data == NULL || len == 0u || hid_svc_id == GATT_SVC_ID_FAIL ||
        !hid_link_ntf_enable[conidx][rpt_info_id]) {
        ++hid_notify_fail;
        return BRIDGE_ERR_STATE;
    }
    if (rpt_info_id < HID_NUM_REPORTS)
    {
        gatt_ntf_t ntf;
        ntf.conidx = conidx;
        ntf.svc_id = hid_svc_id;
        ntf.att_idx = HID_FEATURE_IDX + 4*(rpt_info_id) ;
        ntf.data_len = len;
        ntf.p_data = p_data;
        /* SDK返回void，没有公开busy或发送完成数据；这里只确认提交。 */
        gatt_notification(ntf);
    }
    return BRIDGE_OK;
}

/* 无返回值兼容入口：参数含义同 report_send，丢弃提交状态，失败仍累计诊断计数。 */
void hid_gatt_report_notify(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len)
{
    (void)hid_gatt_report_send(conidx, rpt_info_id, p_data, len);
}

/*********************************************************************
 * @fn      hid_gatt_add_service
 *
 * @brief   栈就绪后注册 HOGP 属性表与回调，设置 ID 1/2/3/3/4 的输入/输出 Reference。
 *          注册结果保存为服务 ID 供发送检查和诊断，不等同 ATT 句柄。
 *
 * @param   None.
 *
 *
 * @return  None.
 */
void hid_gatt_add_service(void)
{
    gatt_service_t hid_profie_svc;

    hid_profie_svc.p_att_tb = hid_profile_att_table;
    hid_profie_svc.att_nb = HID_ATT_NB;
    hid_profie_svc.gatt_msg_handler = hid_gatt_msg_handler;

    hid_rpt_info[0].report_id = 1;     //refer to report map, this is Mouse
    hid_rpt_info[0].report_type = HID_REPORT_TYPE_INPUT;

    hid_rpt_info[1].report_id = 2;      //refer to report map, this is Cosumer Controller
    hid_rpt_info[1].report_type = HID_REPORT_TYPE_INPUT;

    hid_rpt_info[2].report_id = 3;      //refer to report map, this is Keyboard input.
    hid_rpt_info[2].report_type = HID_REPORT_TYPE_INPUT;     //att_table, perm must be GATT_PROP_READ | GATT_PROP_NOTI

    hid_rpt_info[3].report_id = 3;      //refer to report map, this is Keyboard output.
    hid_rpt_info[3].report_type = HID_REPORT_TYPE_OUTPUT;   //att_table, perm must be GATT_PROP_READ | GATT_PROP_WRITE

    hid_rpt_info[4].report_id = 4;
    hid_rpt_info[4].report_type = HID_REPORT_TYPE_INPUT;
    hid_svc_id = gatt_add_service(&hid_profie_svc);
    hid_registration_result = hid_svc_id;
}

/* 返回最近注册服务 ID（初始 FF，失败为 SDK GATT_SVC_ID_FAIL），无参数。 */
uint8_t hid_gatt_registration_result(void)
{
    return hid_registration_result;
}

/* 返回发送前置检查失败累计 uint32 次数，可回绕；不包含未知的空中发送失败。 */
uint32_t hid_gatt_notify_failures(void)
{
    return hid_notify_fail;
}





