/**
  ******************************************************************************
  * @file    hid_service.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   HID over GATT（HOGP）服务的对外接口声明。
  *          给出设备/报告能力宏、属性索引表、报告类型定义，
  *          以及服务注册、报告通知与 CCC 订阅持久化接口。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  * 原始版本版权信息：Copyright (c) 2019, Freqchip，All rights reserved.
  *
  ******************************************************************************
  */

#ifndef HID_SERVICE_H
#define HID_SERVICE_H

/*
 * INCLUDES (包含头文件)
 */
#include <stdio.h>
#include <string.h>
#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"


/*
 * MACROS (宏定义)
 */
/**
  * @brief  设备能力位：描述本服务包含哪些报告与描述符。
  *         这些位组成 HID_DEV，用于条件编译属性索引表。
  */
/// Keyboard Device
#define HID_DEV_KEYBOARD    0x01
/// Mouse Device
#define HID_DEV_MOUSE       0x02
/// Protocol Mode present
#define HID_DEV_PROTO_MODE  0x04
/// Extended Reference Present
#define HID_DEV_MAP_EXT_REF 0x08


/*
*NOTICE: User shold define hid device and report information array number. 
*        Current only support keyboard device.
*/
/**
  * @brief  本工程实际启用的设备能力：键盘 + 鼠标 + Protocol Mode。
  * @note   Protocol Mode（0x2A4E）在 HOGP 里是强制特征，Windows 不读它也能工作，
  *         但 macOS 会读并在缺失时判定设备不合规，故必须编进属性表。
  *         改动后需同步 hid_service.c 中的属性表与报告描述符。
  */
#define HID_DEV (HID_DEV_KEYBOARD|HID_DEV_MOUSE|HID_DEV_PROTO_MODE)
// Number of HID reports defined in the service
/*
 * 服务内定义的报告数量：Keyboard 输入、Keyboard 输出、Mouse、Consumer、
 * System、NKRO 共 6 条；属性表尾部的 HID_ATT_NB 按该值计算总属性数。
 */
#define HID_NUM_REPORTS          6      

/*
 * CONSTANTS (常量定义)
 */

/* HID information flags */
/**
  * @brief  HID Information 特征值中的标志位定义。
  */
#define HID_FLAGS_REMOTE_WAKE           0x01 // RemoteWake
#define HID_FLAGS_NORMALLY_CONNECTABLE  0x02 // NormallyConnectable

/* HID protocol mode values */
/**
  * @brief  HID Protocol Mode 的两种取值：引导模式与报告模式。
  */
#define HID_PROTOCOL_MODE_BOOT      0x00 // Boot Protocol Mode
#define HID_PROTOCOL_MODE_REPORT    0x01 // Report Protocol Mode

/** @defgroup HID_REPORT_TYPE_GROUP */
/**
  * @brief  报告类型定义，取值与 HID 规范中的 Report Type 一致。
  * @note   HID_REPORT_TYPE_WR 是本服务内部扩展位，表示该输入报告可写。
  */
#define HID_REPORT_TYPE_INPUT       0x01
#define HID_REPORT_TYPE_OUTPUT      0x02
#define HID_REPORT_TYPE_FEATURE     0x03
#define HID_REPORT_TYPE_WR          0x10    /// Input report with Write capabilities


// HID service attributes index.
// Attribute index enumeration-- these indexes match array elements above
/**
  * @brief  HID 服务属性索引表，与 hid_service.c 中属性表的元素顺序一一对应。
  * @note   HID_FEATURE_DECL_IDX 起的四项以 4 为步长按报告索引重复，
  *         故总属性数为 HID_IDX_ATT_UNIQ_NB + 4 * HID_NUM_REPORTS。
  *         各项是否参与编译由 HID_DEV 的能力位决定。
  */
enum
{
    HID_SERVICE_IDX,                // HID Service

#if ((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)
    //HID_INCLUDED_SERVICE_IDX,       // Included Service
#endif

    HID_INFO_DECL_IDX,              // HID Information characteristic declaration
    HID_INFO_IDX,                   // HID Information characteristic

    HID_CONTROL_POINT_DECL_IDX,     // HID Control Point characteristic declaration
    HID_CONTROL_POINT_IDX,          // HID Control Point characteristic

    HID_REPORT_MAP_DECL_IDX,        // HID Report Map characteristic declaration
    HID_REPORT_MAP_IDX,             // HID Report Map characteristic

#if ((HID_DEV & HID_DEV_MAP_EXT_REF) == HID_DEV_MAP_EXT_REF)
    HID_REPORT_MAP_EXT_REP_REF,
#endif

#if ((HID_DEV & HID_DEV_PROTO_MODE) == HID_DEV_PROTO_MODE)
    HID_PROTOCOL_MODE_DECL_IDX,     // HID Protocol Mode characteristic declaration
    HID_PROTOCOL_MODE_IDX,          // HID Protocol Mode characteristic
#endif

#if ((HID_DEV & HID_DEV_KEYBOARD) == HID_DEV_KEYBOARD)
    HID_BOOT_KEY_IN_DECL_IDX,       // HID Boot Keyboard Input Report declaration
    HID_BOOT_KEY_IN_IDX,            // HID Boot Keyboard Input Report
    HID_BOOT_KEY_IN_CCCD_IDX,       // HID Boot Keyboard Input Report characteristic client characteristic configuration

    HID_BOOT_KEY_OUT_DECL_IDX,      // HID Boot Keyboard Output Report declaration
    HID_BOOT_KEY_OUT_IDX,           // HID Boot Keyboard Output Report
#endif

#if ((HID_DEV & HID_DEV_MOUSE) == HID_DEV_MOUSE)
    HID_BOOT_MOUSE_IN_DECL_IDX,     // HID Boot Mouse Input Report declaration
    HID_BOOT_MOUSE_IN_IDX,          // HID Boot Mouse Input Report
    HID_BOOT_MOUSE_IN_CCCD_IDX,     // HID Boot Mouse Input Report characteristic client characteristic configuration
#endif
    HID_IDX_ATT_UNIQ_NB,

    HID_FEATURE_DECL_IDX = HID_IDX_ATT_UNIQ_NB,           // Feature Report declaration
    HID_FEATURE_IDX,                // Feature Report
    HID_REPORT_REF_FEATURE_IDX,     // HID Report Reference characteristic descriptor, feature
    HID_FEATURE_CCCD_IDX,

    HID_ATT_NB = HID_IDX_ATT_UNIQ_NB + (4* (HID_NUM_REPORTS)),
};
/*
 * TYPEDEFS (类型定义)
 */

// HID report mapping table
/**
  * @brief  HID 报告映射项：描述一条报告的报告号与报告类型。
  * @note   该结构体内容会原样作为 Report Reference 描述符返回给主机，
  *         因此字段顺序与长度不可修改。
  */
typedef struct
{
    ///Report ID, refer to report map.
    uint8_t report_id;
    ///Report Type, define report id type, see HID Report type
    uint8_t report_type;
} hid_report_ref_t;

/*
 * GLOBAL VARIABLES (全局变量)
 */
/* HID 服务在 ATT 数据库中的服务号，由 hid_gatt_add_service() 设置。 */
extern uint8_t hid_svc_id;
/*
 * LOCAL VARIABLES (本地变量)
 */


/*
 * PUBLIC FUNCTIONS (全局函数)
 */
 
/**
  * @fn      hid_gatt_add_service
  * @brief   创建 HID 服务：装载 CCC 缓存、填写报告信息表，
  *          并把标准 HID 服务与原始报告服务添加到 ATT 数据库。
  * @param   None
  * @retval  None
  */
void hid_gatt_add_service(void);
/**
  * @fn      hid_gatt_reset_ccc
  * @brief   清理绑定时重置主机 CCC 订阅状态。
  * @param   None
  * @retval  None
  */
void hid_gatt_reset_ccc(void);
/**
  * @fn      hid_gatt_ccc_sync
  * @brief   主循环调用：把变化后的 CCC 防抖持久化到 Flash。
  * @param   None
  * @retval  None
  */
void hid_gatt_ccc_sync(void);
/**
  * @fn      hid_gatt_report_notify
  * @brief   发送 HID 报告通知（按键、鼠标、多媒体等）。
  * @param   conidx: 目标链路索引
  * @param   rpt_info_id: 报告索引，见 hid_service.c 的 hid_rpt_info[HID_NUM_REPORTS]
  * @param   p_data: 报告数据首地址
  * @param   len: 报告数据长度
  * @retval  true 表示已提交给协议栈；false 表示发送条件不满足
  */
bool hid_gatt_report_notify(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len);
/*
 * 原始透传报告的报告索引与长度：索引 6 落在标准报告之外，
 * 由第二个（原始）HID 服务的 32 字节 Input/Output 报告承载。
 */
#define HID_RAW_LOGICAL_REPORT_ID 6u
#define HID_RAW_REPORT_SIZE 32u
/**
  * @fn      hid_service_enable
 * @brief   HID 服务只有在链路加密后才有效，故需在链路加密完成后调用本函数。
 * @param   conidx: 链路索引
 * @retval  None
 */
void hid_service_enable(uint8_t conidx);

#endif







