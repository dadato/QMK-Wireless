/**
 * Copyright (c) 2019, Freqchip
 *
 * All rights reserved.
 *
 *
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
/// Keyboard Device
#define HID_DEV_KEYBOARD    0x01
/// Mouse Device
#define HID_DEV_MOUSE       0x02
/// Protocol Mode present
#define HID_DEV_PROTO_MODE  0x04
/// Extended Reference Present
#define HID_DEV_MAP_EXT_REF 0x08


/* HID_DEV 仅控制 Boot/可选属性是否编入；Report Map 仍同时定义鼠标、消费、
 * 键盘及系统输入。五个 Report 特征包含四个输入与一个键盘 LED 输出，
 * 不能把 HID_NUM_REPORTS 当作 Report ID 最大值或仅键盘报表数量。 */
#define HID_DEV (HID_DEV_KEYBOARD)
// Number of HID reports defined in the service
#define HID_NUM_REPORTS          5

/*
 * CONSTANTS (常量定义)
 */

/* HID information flags */
#define HID_FLAGS_REMOTE_WAKE           0x01 // RemoteWake
#define HID_FLAGS_NORMALLY_CONNECTABLE  0x02 // NormallyConnectable

/* HID protocol mode values */
#define HID_PROTOCOL_MODE_BOOT      0x00 // Boot Protocol Mode
#define HID_PROTOCOL_MODE_REPORT    0x01 // Report Protocol Mode

/** @defgroup HID_REPORT_TYPE_GROUP */
#define HID_REPORT_TYPE_INPUT       0x01
#define HID_REPORT_TYPE_OUTPUT      0x02
#define HID_REPORT_TYPE_FEATURE     0x03
#define HID_REPORT_TYPE_WR          0x10    /// Input report with Write capabilities


/* 本地服务属性下标，与实现中的指定初始化数组一致，不是远端 ATT 句柄。
 * 公共/Boot 属性之后，每个 Report 槽固定占 4 项：声明、值、Report Reference、CCCD。
 * FEATURE 命名沿用 SDK 模板；实际类型由 Reference 的 report_type 决定，不全是 Feature。
 * 槽 0/1/2/3/4 对应 ID 1鼠标输入/2消费输入/3键盘输入/3键盘输出/4系统输入。 */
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

/* Report Reference 的两字节布局：[Report ID, Report Type]。
 * GATT Report 值不附加 ID，主机凭此描述符与 Report Map 匹配。 */
typedef struct
{
    /* Report Map 中的 ID，键盘输入/输出都为 3。 */
    uint8_t report_id;
    /* HID_REPORT_TYPE_*：输入 1、输出 2、特征 3。 */
    uint8_t report_type;
} hid_report_ref_t;

/*
 * GLOBAL VARIABLES (全局变量)
 */
/* SDK 注册服务 ID，不是 ATT 句柄；GATT_SVC_ID_FAIL 表示注册失败。 */
extern uint8_t hid_svc_id;
/*
 * LOCAL VARIABLES (本地变量)
 */


/*
 * PUBLIC FUNCTIONS (全局函数)
 */
 
/*********************************************************************
 * @fn      hid_gatt_add_service
 *
 * @brief   栈就绪后设置五个 Report Reference 并注册 HOGP 本地服务。
 *
 * @param   None.
 * 
 * @return  None.
 */
void hid_gatt_add_service(void);
/* 返回最近注册的 SDK 服务 ID（初始 FF，失败为 GATT_SVC_ID_FAIL），不是 ATT 句柄。 */
uint8_t hid_gatt_registration_result(void);
/* 返回发送前置检查失败累计次数（uint32 可回绕），不包含 SDK 未公开的空中失败。 */
uint32_t hid_gatt_notify_failures(void);
/* conidx 为 SDK 连接索引（<20），rpt_info_id 为 0~4 的表槽而非 Report ID，
 * p_data 为不含 ID 的报表值，len 为字节数；本函数不校验与 Report Map 的长度一致性。
 * 返回 STATE（参数/注册/订阅前置条件不满足）或 OK（仅向 void SDK 通知接口提交）。
 * 每条连接、每个 Report 的 CCCD 独立；LED 输出写不能开启输入订阅。 */
int hid_gatt_report_send(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len);
/*********************************************************************
 * @fn      hid_gatt_report_notify
 *
 * @brief   兼容无返回值的通知入口，调用 report_send 并丢弃其状态。
 *
 *
 * @param   conidx      - SDK 连接索引（<20）。
 *          rpt_info_id - Report 表槽 0~4，非 Report ID。
 *          len         - p_data 的字节数。
 *          p_data      - 不含 Report ID 的报表值。
 *
 * @return  none.
 */
void hid_gatt_report_notify(uint8_t conidx, uint8_t rpt_info_id, uint8_t *p_data, uint16_t len);
/*********************************************************************
 * @fn      hid_service_enable
 *
 * @brief   SDK 兼容占位入口，当前实现无操作；不能用它开启通知或证明链路已加密。
 *
 * @param   conidx - SDK 连接索引，当前实现不使用。
 *
 * @return  none.
 */
void hid_service_enable(uint8_t conidx);

#endif







