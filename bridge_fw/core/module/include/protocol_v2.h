/**
  ******************************************************************************
  * @file    protocol_v2.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   主控与模组之间协议 UART 的 V2 帧格式定义。
  *          定义帧头常量、帧类型、命令号、事件号、错误码，以及 V2 帧、状态、
  *          HID、命令、ACK、事件等结构体与编解码接口。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef PROTOCOL_V2_H
#define PROTOCOL_V2_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 帧格式常量 ------------------------------ */

#define PROTOCOL_V2_SOF0              0xD3u    /*!< 帧起始字节 0 */
#define PROTOCOL_V2_SOF1              0x91u    /*!< 帧起始字节 1 */
#define PROTOCOL_V2_VERSION           0x03u    /*!< 协议版本号 */
#define PROTOCOL_V2_HEADER_SIZE       6u       /*!< 帧头长度：SOF0/SOF1/版本/类型/序号/长度 */
#define PROTOCOL_V2_CRC_SIZE          4u       /*!< 帧尾 CRC32 长度 */
#define PROTOCOL_V2_MAX_PAYLOAD       64u      /*!< 单帧最大载荷字节数 */
#define PROTOCOL_V2_RAW_SIZE          32u      /*!< RAW 报表载荷固定字节数 */
#define PROTOCOL_V2_MAX_FRAME_SIZE    (PROTOCOL_V2_HEADER_SIZE + PROTOCOL_V2_MAX_PAYLOAD + PROTOCOL_V2_CRC_SIZE)  /*!< 单帧最大总长度 */
#define PROTOCOL_V2_PIN_ENTRY_BYTES   5u       /*!< 引脚表单个条目占用的字节数 */
#define PROTOCOL_V2_PARAM_MAX         16u      /*!< 命令参数区最大字节数 */
#define PROTOCOL_V2_BLE_NAME_MAX      12u      /*!< BLE 名称产品部分最大字节数（不含通道后缀） */
#define PROTOCOL_V2_BLE_MANUFACTURER_MAX 24u   /*!< DIS 制造商名称最大字节数 */
#define PROTOCOL_V2_BLE_PRODUCT_NAME_MAX 24u   /*!< DIS 产品（型号）名称最大字节数 */
#define PROTOCOL_V2_USB_NAME_MAX      21u      /*!< USB 产品字符串最大字节数 */
#define PROTOCOL_V2_USB_MANUFACTURER_MAX 21u   /*!< USB 厂商字符串最大字节数 */

/* ------------------------------ 帧类型 ------------------------------ */

/**
  * @brief  V2 帧的类型号（帧头 type 字段）。
  */
typedef enum {
    PROTOCOL_V2_TYPE_STATUS     = 0x20u,    /*!< 模组 → 主控：状态帧 */
    PROTOCOL_V2_TYPE_HID_INPUT  = 0x21u,    /*!< 主控 → 模组：HID 输入报表 */
    PROTOCOL_V2_TYPE_COMMAND    = 0x22u,    /*!< 主控 → 模组：命令 */
    PROTOCOL_V2_TYPE_ACK        = 0x23u,    /*!< 模组 → 主控：命令应答 */
    PROTOCOL_V2_TYPE_EVENT      = 0x24u,    /*!< 模组 → 主控：异步事件 */
    PROTOCOL_V2_TYPE_HID_OUTPUT = 0x25u,    /*!< 模组 → 主控：HID 输出（指示灯） */
    PROTOCOL_V2_TYPE_GPIO_STATE = 0x26u,    /*!< 模组 → 主控：引脚电平快照 */
    PROTOCOL_V2_TYPE_RAW        = 0x27u,    /*!< 主控 → 模组：原始报表数据 */
    PROTOCOL_V2_TYPE_BATTERY_VOLTAGE = 0x28u, /*!< 模组 → 主控：电池电压详情 */
    PROTOCOL_V2_TYPE_RF_TEST_STATUS  = 0x29u, /*!< 模组 → 主控：射频测试状态 */
    PROTOCOL_V2_TYPE_BUILD_TIME      = 0x2Au, /*!< 模组 → 主控：编译日期时间 */
    PROTOCOL_V2_TYPE_HOST_POWER      = 0x2Bu, /*!< 模组 → 主控：主机电源状态 */
} protocol_v2_type_t;

/* ------------------------------ 错误码 ------------------------------ */

/**
  * @brief  ACK 中携带的处理结果码。
  */
typedef enum {
    PROTOCOL_V2_ERR_OK                  = 0x00u,   /*!< 成功受理 */
    PROTOCOL_V2_ERR_BAD_CRC             = 0x01u,   /*!< CRC 校验失败 */
    PROTOCOL_V2_ERR_BAD_LENGTH          = 0x02u,   /*!< 长度字段与实际载荷不符 */
    PROTOCOL_V2_ERR_UNSUPPORTED_VERSION = 0x03u,   /*!< 协议版本不支持 */
    PROTOCOL_V2_ERR_UNKNOWN_TYPE        = 0x04u,   /*!< 未知帧类型 */
    PROTOCOL_V2_ERR_ACK_TIMEOUT         = 0x05u,   /*!< 等待 ACK 超时 */
    PROTOCOL_V2_ERR_BUSY                = 0x06u,   /*!< 忙，可用原序号重试 */
    PROTOCOL_V2_ERR_LINK_UNAVAILABLE    = 0x07u,   /*!< 无线链路不可用，业务被拒 */
} protocol_v2_error_t;

/* ------------------------------ 命令号 ------------------------------ */

/**
  * @brief  主控下发的命令号（COMMAND 帧 payload[0]）。
  */
typedef enum {
    PROTOCOL_V2_CMD_ENTER_BOOT         = 0x08u,   /*!< 请求进入 BOOT 收包模式 */
    PROTOCOL_V2_CMD_SET_MODE           = 0x31u,   /*!< 设置工作模式 */
    PROTOCOL_V2_CMD_SET_CHANNEL        = 0x32u,   /*!< 设置 BLE 通道 */
    PROTOCOL_V2_CMD_RECONNECT          = 0x33u,   /*!< 发起回连 */
    PROTOCOL_V2_CMD_PAIR               = 0x34u,   /*!< 发起配对广播 */
    PROTOCOL_V2_CMD_CLEAR_BONDING      = 0x35u,   /*!< 清除配对信息 */
    PROTOCOL_V2_CMD_SLEEP              = 0x36u,   /*!< 睡眠请求 */
    PROTOCOL_V2_CMD_RESET              = 0x37u,   /*!< 软复位 */
    PROTOCOL_V2_CMD_GET_STATUS         = 0x38u,   /*!< 请求立即上报状态 */
    PROTOCOL_V2_CMD_SET_OFFLINE        = 0x39u,   /*!< 设置离线模式 */
    PROTOCOL_V2_CMD_SET_BATTERY_STATUS = 0x3Au,   /*!< 外部输入模式下上报电量 */
    PROTOCOL_V2_CMD_SET_BLE_NAME       = 0x3Bu,   /*!< 设置 BLE 名称产品部分 */
    PROTOCOL_V2_CMD_SET_PIN_CONFIG     = 0x3Cu,   /*!< 下发引脚表（仅 RAM 生效） */
    PROTOCOL_V2_CMD_COMMIT_PIN_CONFIG  = 0x3Du,   /*!< 持久化当前引脚表 */
    PROTOCOL_V2_CMD_RESET_PIN_CONFIG   = 0x3Eu,   /*!< 引脚表恢复出厂默认 */
    PROTOCOL_V2_CMD_GET_PIN_STATE      = 0x40u,   /*!< 读取引脚电平快照 */
    PROTOCOL_V2_CMD_CONFIG_BATTERY_SAMPLE = 0x41u, /*!< 配置电量采样周期与分压比 */
    PROTOCOL_V2_CMD_SET_BATTERY_SOURCE = 0x42u,   /*!< 切换电量来源（外部输入/自采样） */
    PROTOCOL_V2_CMD_GET_BATTERY_VOLTAGE = 0x43u,  /*!< 读取电池电压详情 */
    PROTOCOL_V2_CMD_SET_USB_NAME = 0x44u,         /*!< 设置接收器 USB 产品字符串 */
    PROTOCOL_V2_CMD_SET_USB_IDS = 0x45u,          /*!< 设置接收器 USB VID/PID */
    PROTOCOL_V2_CMD_RF_TEST_START = 0x46u,        /*!< 开始射频测试 */
    PROTOCOL_V2_CMD_RF_TEST_STOP = 0x47u,         /*!< 停止射频测试 */
    PROTOCOL_V2_CMD_RF_TEST_GET_STATUS = 0x48u,   /*!< 读取射频测试状态 */
    PROTOCOL_V2_CMD_SET_BLE_IDS       = 0x49u,    /*!< 设置 DIS PnP VID/PID */
    PROTOCOL_V2_CMD_GET_BUILD_TIME    = 0x4Au,    /*!< 读取编译日期时间 */
    PROTOCOL_V2_CMD_SET_BLE_BATTERY_REPORT = 0x4Bu, /*!< 开关 BLE 电量上报 */
    PROTOCOL_V2_CMD_FACTORY_RESET     = 0x4Cu,    /*!< 恢复出厂设置 */
    PROTOCOL_V2_CMD_SET_BLE_MANUFACTURER = 0x4Du, /*!< 设置 DIS 制造商名称 */
    PROTOCOL_V2_CMD_SET_BLE_PRODUCT_NAME = 0x4Eu, /*!< 设置 DIS 产品名称 */
    PROTOCOL_V2_CMD_SET_USB_MANUFACTURER = 0x4Fu, /*!< 设置接收器 USB 厂商字符串 */
    PROTOCOL_V2_CMD_SET_USB_AUTO_SYNC = 0x50u,    /*!< 开关配对后 USB 配置自动同步 */
    PROTOCOL_V2_CMD_DEEP_SLEEP         = 0x51u,   /*!< 请求进入模组深睡（UART RX 唤醒） */
} protocol_v2_command_id_t;

/* ------------------------------ 电量状态位 ------------------------------ */

#define PROTOCOL_V2_BATTERY_STATE_CHARGING 0x01u   /*!< 正在充电 */
#define PROTOCOL_V2_BATTERY_STATE_FULL     0x02u   /*!< 已充满 */
#define PROTOCOL_V2_BATTERY_STATE_LOW      0x04u   /*!< 低电量 */
#define PROTOCOL_V2_LED_BATTERY_CHARGING   0x80u   /*!< 指示灯位：充电中 */
#define PROTOCOL_V2_LED_BATTERY_FULL       0x40u   /*!< 指示灯位：已充满 */
#define PROTOCOL_V2_BATTERY_INPUT_CHARGE   0x01u   /*!< 外部输入位：充电中 */
#define PROTOCOL_V2_BATTERY_INPUT_FULL     0x02u   /*!< 外部输入位：已充满 */

/* ------------------------------ 事件号 ------------------------------ */

/**
  * @brief  模组主动上报的事件号（EVENT 帧 payload[0]）。
  */
typedef enum {
    PROTOCOL_V2_EVT_LINK_STATE_CHANGED = 0x01u,   /*!< 模式/通道/链路状态变化 */
    PROTOCOL_V2_EVT_BATTERY_LOW        = 0x02u,   /*!< 进入低电量 */
    PROTOCOL_V2_EVT_CHARGE_CHANGED     = 0x03u,   /*!< 充电/充满状态变化 */
    PROTOCOL_V2_EVT_PROTOCOL_ERROR     = 0x04u,   /*!< 协议解析或校验错误 */
    PROTOCOL_V2_EVT_USB_CONFIG_RESULT  = 0x05u,   /*!< 接收器 USB 配置同步结果 */
    PROTOCOL_V2_EVT_WAKEUP             = 0x06u,   /*!< 从深睡唤醒 */
    PROTOCOL_V2_EVT_HOST_POWER_CHANGED = 0x07u,   /*!< 主机电源状态（挂起/恢复）变化 */
} protocol_v2_event_id_t;

/* ------------------------------ 帧与载荷结构 ------------------------------ */

/**
  * @brief  解码后的 V2 帧通用表示。
  */
typedef struct {
    uint8_t type;                                /*!< 帧类型，protocol_v2_type_t 取值 */
    uint8_t seq;                                 /*!< 帧序号，用于 ACK 与停等重传匹配 */
    uint8_t payload_len;                         /*!< 载荷有效字节数 */
    uint8_t payload[PROTOCOL_V2_MAX_PAYLOAD];    /*!< 载荷内容 */
} protocol_v2_frame_t;

/**
  * @brief  STATUS 帧的字段集合。
  */
typedef struct {
    uint8_t mode;               /*!< 当前工作模式，device_mode_t 取值 */
    uint8_t channel;            /*!< 当前 BLE 通道号（0 起） */
    uint8_t link_state;         /*!< 链路状态，link_state_t 取值 */
    uint8_t led_mask;           /*!< 指示灯掩码 */
    uint8_t battery_percent;    /*!< 电量百分比 0..100 */
    uint8_t battery_state;      /*!< 电量状态位，PROTOCOL_V2_BATTERY_STATE_* 组合 */
    uint8_t link_intent;        /*!< 链路意图，link_intent_t 取值 */
    uint8_t profile_tag;        /*!< 当前引脚表指纹，用于主控确认配置生效 */
} protocol_v2_status_t;

/**
  * @brief  HID 报表的上线格式。
  */
typedef struct {
    uint8_t report_id;      /*!< 报表 ID；RAW 固定为 6 */
    uint8_t flags;          /*!< 保留标志，当前必须为 0 */
    uint8_t length;         /*!< 后续数据字节数 */
    uint8_t data[PROTOCOL_V2_MAX_PAYLOAD - 3u];  /*!< 报表数据 */
} protocol_v2_hid_t;

/**
  * @brief  COMMAND 帧解析后的命令表示。
  */
typedef struct {
    uint8_t command_id;     /*!< 命令号，protocol_v2_command_id_t 取值 */
    uint8_t param_len;      /*!< 参数有效字节数 */
    uint8_t params[PROTOCOL_V2_PARAM_MAX];  /*!< 参数内容 */
} protocol_v2_command_t;

/* 成功 ACK 表示业务已受理（可进入有界队列），不保证无线送达或持久化完成。 */
/**
  * @brief  ACK 帧字段集合。
  */
typedef struct {
    uint8_t ack_type;       /*!< 被应答帧的类型 */
    uint8_t ack_seq;        /*!< 被应答帧的序号 */
    uint8_t status;         /*!< 处理结果，protocol_v2_error_t 取值 */
} protocol_v2_ack_t;

/**
  * @brief  EVENT 帧字段集合。
  */
typedef struct {
    uint8_t event_id;       /*!< 事件号，protocol_v2_event_id_t 取值 */
    uint8_t param_len;      /*!< 参数有效字节数 */
    uint8_t params[8u];     /*!< 参数内容，按事件号解释 */
} protocol_v2_event_t;

/* ------------------------------ 解码器 ------------------------------ */

/**
  * @brief  逐字节解码结果。
  */
typedef enum {
    PROTOCOL_V2_DECODE_NEED_MORE = 0,   /*!< 尚未收全一帧，需要继续喂字节 */
    PROTOCOL_V2_DECODE_FRAME_READY,     /*!< 成功解出一帧 */
    PROTOCOL_V2_DECODE_BAD_CRC,         /*!< CRC 校验失败 */
    PROTOCOL_V2_DECODE_BAD_LENGTH,      /*!< 长度字段越界或与实际不符 */
    PROTOCOL_V2_DECODE_BAD_VERSION,     /*!< 协议版本不支持 */
    PROTOCOL_V2_DECODE_UNKNOWN_TYPE,    /*!< 未知帧类型 */
} protocol_v2_decode_result_t;

/**
  * @brief  解码器的接收状态机状态。
  */
typedef enum {
    PROTOCOL_V2_RX_WAIT_SOF0 = 0,   /*!< 等待帧起始字节 0 */
    PROTOCOL_V2_RX_WAIT_SOF1,       /*!< 等待帧起始字节 1 */
    PROTOCOL_V2_RX_HEADER,          /*!< 接收帧头剩余字节 */
    PROTOCOL_V2_RX_PAYLOAD,         /*!< 接收载荷 */
    PROTOCOL_V2_RX_CRC,             /*!< 接收 CRC32 */
} protocol_v2_rx_state_t;

/**
  * @brief  协议解码器上下文，由接收路径独占写入、主循环读取。
  */
typedef struct {
    protocol_v2_rx_state_t state;   /*!< 当前状态机状态 */
    uint8_t header_received;        /*!< 帧头已收字节数 */
    uint8_t payload_received;       /*!< 载荷已收字节数 */
    uint8_t crc_received;           /*!< CRC 已收字节数 */
    uint8_t payload_len;            /*!< 本帧载荷长度 */
    uint16_t frame_len;             /*!< 本帧总长度 */
    uint32_t crc_calculated;        /*!< 逐字节累加的 CRC32 中间值 */
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];  /*!< 原始帧缓存，用于整帧校验 */
} protocol_v2_decoder_t;

/* ------------------------------ 接口函数声明 ------------------------------ */

/* 计算一段数据的 CRC32，与帧尾校验字段一致。 */
uint32_t protocol_v2_crc32(const uint8_t *data, size_t length);
/* 由引脚表内容计算配置指纹，写入 STATUS.profile_tag。 */
uint8_t protocol_v2_profile_tag(const uint8_t *entries, uint8_t count);
/* 校验命令帧的帧类型、长度与命令号是否自洽。 */
protocol_v2_error_t protocol_v2_validate_command(const protocol_v2_frame_t *frame);
/* 把解码器初始化为等待帧起始字节的状态。 */
void protocol_v2_decoder_init(protocol_v2_decoder_t *decoder);
/* 复位解码器的接收进度，清空半帧数据。 */
void protocol_v2_decoder_reset(protocol_v2_decoder_t *decoder);
/* 喂入一个字节并推进状态机，解出完整帧时通过 out_frame 返回。 */
protocol_v2_decode_result_t protocol_v2_decoder_feed(protocol_v2_decoder_t *decoder,
                                                     uint8_t byte,
                                                     protocol_v2_frame_t *out_frame);
/* 把一帧编码成待发送的字节流，返回写入的字节数（0 表示容量不足）。 */
uint16_t protocol_v2_encode(const protocol_v2_frame_t *frame,
                            uint8_t *out_buffer, uint16_t out_capacity);
/* 组装 STATUS 帧。 */
bool protocol_v2_build_status(uint8_t seq, const protocol_v2_status_t *status,
                              protocol_v2_frame_t *out_frame);
/* 组装 HID 输入报表帧。 */
bool protocol_v2_build_hid(uint8_t seq, const protocol_v2_hid_t *hid,
                           protocol_v2_frame_t *out_frame);
/* 组装 COMMAND 帧。 */
bool protocol_v2_build_command(uint8_t seq, const protocol_v2_command_t *command,
                               protocol_v2_frame_t *out_frame);
/* 直接按命令号与参数原样组装 COMMAND 帧。 */
bool protocol_v2_build_command_raw(uint8_t seq, uint8_t command_id,
                                   const uint8_t *params, uint8_t param_len,
                                   protocol_v2_frame_t *out_frame);
/* 组装 ACK 帧。 */
bool protocol_v2_build_ack(uint8_t seq, const protocol_v2_ack_t *ack,
                           protocol_v2_frame_t *out_frame);
/* 组装 EVENT 帧。 */
bool protocol_v2_build_event(uint8_t seq, const protocol_v2_event_t *event,
                             protocol_v2_frame_t *out_frame);
/* 组装 HID 输出（指示灯）帧。 */
bool protocol_v2_build_hid_output(uint8_t seq, uint8_t led_mask,
                                  protocol_v2_frame_t *out_frame);
/* 组装引脚电平快照帧，levels 为电平、valid_mask 为有效位。 */
bool protocol_v2_build_gpio_state(uint8_t seq, uint32_t levels, uint32_t valid_mask,
                                  protocol_v2_frame_t *out_frame);
/* 组装 RAW 报表帧。 */
bool protocol_v2_build_raw(uint8_t seq, const uint8_t *data, uint8_t len,
                           protocol_v2_frame_t *out_frame);

#ifdef __cplusplus
}
#endif

#endif
