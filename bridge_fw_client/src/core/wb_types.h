/* 逻辑模型：与具体模组命令集无关的公共契约。
 *
 * 上层（app/）与通用服务层（core/）只使用这里的模式、状态与逻辑请求；
 * 线上编码、命令字、STATUS 字段布局全部由 module/ 下的驱动决定。
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

/* ---- 逻辑工作模式（QMK/UI 枚举，发送时由模组驱动转线上编码） ---- */
#define WB_MODE_USB 0u
#define WB_MODE_BLE 1u
#define WB_MODE_BLE_PAIR 2u
#define WB_MODE_2G4 3u
#define WB_MODE_2G4_PAIR 4u

/* ---- 无线状态（直接透传给板级显示层） ---- */
#define WB_WL_USB 0u
#define WB_WL_IDLE 1u
#define WB_WL_BLE_PAIRING 2u
#define WB_WL_2G4_PAIRING 3u
#define WB_WL_BLE_LINKED 4u
#define WB_WL_2G4_LINKED 5u
#define WB_WL_BLE_DISCONN 6u
#define WB_WL_2G4_DISCONN 7u
#define WB_WL_SLEEP 9u /* 本地OFFLINE状态，不表示模块深睡 */
#define WB_WL_UNKNOWN 0xFFu

/* ---- 会话层错误码（协议错误码保持原值，不映射为旧UI错误） ---- */
#define WB_ECODE_UNKNOWN_TYPE 0x04u
#define WB_ECODE_TIMEOUT 0x05u
#define WB_ECODE_BUSY 0x06u

/* ---- 对外报告类别：模组驱动负责映射到自己的 report_id ---- */
typedef enum {
    WB_HID_KEYBOARD = 0,
    WB_HID_NKRO,
    WB_HID_MOUSE,
    WB_HID_CONSUMER,
    WB_HID_SYSTEM,
    WB_HID_COUNT
} wb_hid_t;

/* QMK 报告长度，与具体模组无关。 */
#define WB_REPORT_KBD_LEN 8u
#define WB_REPORT_NKRO_LEN 31u
#define WB_REPORT_MOUSE_LEN 4u
#define WB_REPORT_CONSUMER_LEN 2u
#define WB_REPORT_SYSTEM_LEN 1u

uint8_t wb_report_len(wb_hid_t kind);

/* ---- 逻辑请求：core 只说“要做什么”，模组驱动负责编码 ---- */
typedef enum {
    WB_REQ_SET_MODE,       /* arg[0] = WB_MODE_* 目标模式 */
    WB_REQ_SET_PROFILE,    /* arg[0] = 槽位 1..N */
    WB_REQ_PAIR,
    WB_REQ_CLEAR_BOND,
    WB_REQ_RECONNECT,
    WB_REQ_RESET,
    WB_REQ_OFFLINE,        /* arg[0] = 0 恢复 / 1 离线 */
    WB_REQ_DEEP_SLEEP,
    WB_REQ_GET_STATUS,
    WB_REQ_BATTERY,        /* arg[0] = 百分比, arg[1] = 充电位 */
    WB_REQ_GET_BATTERY_VOLTAGE,
    WB_REQ_SET_USB_IDS,    /* 4 字节小端 VID/PID */
    WB_REQ_SET_USB_NAME,
    WB_REQ_SET_USB_MANUFACTURER,
    WB_REQ_SET_USB_AUTO_SYNC,
    WB_REQ_BLE_BATTERY_REPORT,
    WB_REQ_SET_BLE_IDS,
    WB_REQ_SET_BLE_MANUFACTURER,
    WB_REQ_SET_BLE_PRODUCT,
    WB_REQ_SET_BLE_NAME,
    WB_REQ_GET_BUILD_TIME,
    WB_REQ_COUNT
} wb_req_t;

/* ---- 模组上报后折算出的逻辑状态 ---- */
typedef struct {
    uint8_t  mode;     /* WB_MODE_* */
    uint8_t  link;     /* 0 断开 / 1 已连接 */
    uint8_t  profile;  /* 槽位 1..N */
    uint8_t  led;
    uint8_t  batt_pct;
    uint16_t batt_mv;
    bool     charging;
    uint8_t  state;    /* 原始状态字段，供诊断透传 */
    uint8_t  intent;
    uint8_t  tag;
} wb_mod_state_t;
