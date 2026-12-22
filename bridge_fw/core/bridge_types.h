/* 公共类型与错误码 */
#ifndef BRIDGE_TYPES_H
#define BRIDGE_TYPES_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* 说明：键盘侧 UART 数据面协议（旧 AA55 帧）已随键盘目标整体移除，
 * 本文件只保留接收器仍在使用的类型和 BOOT 命令字：
 *   - HID 报文类型码（射频数据面载荷首字节，沿用历史编号 0x10..0x15）
 *   - 射频链路包类型 / 状态 / 返回码 / 报表长度
 *   - BOOT 命令字（外层帧已改为 D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE） */

/* ---------------- BOOT 升级通道（boot/<chip>/ 与 web/ota 共用） ----------------
 * 外层帧：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE；
 * COMMAND TYPE=0x22，载荷 [cmd,param_len,params]；ACK TYPE=0x23，载荷 [22,seq,status]。
 * FW_BEGIN 参数为 [total_len u32 LE][crc32 u32 LE]（CRC32覆盖补齐后镜像）。
 * 只包含 BOOT 命令；接收器数据面不走这套命令。 */
#define CMD_GET_VERSION        0x01u
#define CMD_GET_STATUS         0x02u
#define CMD_ENTER_BOOT         0x08u
#define CMD_GET_MODE           0x0Cu
#define CMD_GET_WIRELESS_STATE 0x0Eu
#define CMD_FW_BEGIN           0x21u
#define CMD_FW_DATA            0x22u
#define CMD_FW_END             0x23u
#define CMD_FW_ABORT           0x24u
#define CMD_PING               0x7Fu
#define EVT_PONG               0x7Fu

/* ---------------- 帧标志 ---------------- */
#define BRIDGE_FLAG_ACK_REQ  0x01u
#define BRIDGE_FLAG_ACK      0x02u
#define BRIDGE_FLAG_ERR      0x04u

/* ---------------- EVT_ERROR 错误码 ---------------- */
#define BRIDGE_ECODE_CRC         0x01u
#define BRIDGE_ECODE_UART_LOST   0x02u
#define BRIDGE_ECODE_RADIO       0x03u
#define BRIDGE_ECODE_PAIR        0x04u
#define BRIDGE_ECODE_ACK_TIMEOUT 0x05u
#define BRIDGE_ECODE_PARAM       0x06u
#define BRIDGE_ECODE_STATE       0x07u
#define BRIDGE_ECODE_ROLLOVER    0x08u

/* ---------------- HID 报文类型码（射频数据面） ---------------- */
#define CMD_HID_KEYBOARD     0x10u
#define CMD_HID_NKRO         0x11u
#define CMD_HID_CONSUMER     0x12u
#define CMD_HID_MOUSE        0x13u
#define CMD_HID_SYSTEM       0x14u
#define CMD_HID_RELEASE      0x15u

/* ---------------- 透传通道类型（port_tunnel_send 的 kind） ---------------- */
#define BRIDGE_TUNNEL_USB    0x01u
#define BRIDGE_TUNNEL_BLE    0x02u

/* ---------------- 名称设置目标（port_set_name 的 target） ---------------- */
#define BRIDGE_NAME_TARGET_BLE  0x00u
#define BRIDGE_NAME_TARGET_USB  0x01u
#define BRIDGE_NAME_TARGET_USB_MANUFACTURER 0x02u

/* ---------------- 电量载荷标志位 ---------------- */
#define BRIDGE_BATT_FLAG_CHARGING 0x01u   /* bit0：正在充电 */

/* 透传单帧载荷上限（受 BRIDGE_MAX_PAYLOAD=64 限制） */
#define BRIDGE_TUNNEL_USB_LEN  64u
#define BRIDGE_TUNNEL_BLE_LEN  32u

/* 射频链路包类型：2.4G 数据面在载荷前置 1 字节类型（HID 报文 / 透传 / 心跳） */
#define BRIDGE_RADIO_PKT_HID       0x01u
#define BRIDGE_RADIO_PKT_TUNNEL    0x02u
#define BRIDGE_RADIO_PKT_HEARTBEAT 0x03u   /* 空载荷保活帧：仅维持链路活性，不派发 */
#define BRIDGE_RADIO_PKT_PAIR      0x05u   /* 配对帧：载荷 = [sub][kbd_id 4][rand 4][...]（见 bridge_rf24pair.h） */
#define BRIDGE_RADIO_PKT_HOST      0x06u   /* 主机电源状态：载荷 = [state]（Dongle → 键盘，BRIDGE_HOST_*） */

/* ---------------- 主机电源状态（BRIDGE_RADIO_PKT_HOST） ---------------- */
#define BRIDGE_HOST_AWAKE    0u   /* 主机运行 / 已从挂起恢复 */
#define BRIDGE_HOST_SUSPEND  1u   /* 主机挂起（睡眠） */

/* ---------------- 睡眠分级 ---------------- */
#define BRIDGE_SLEEP_WAKE    0u   /* 退出睡眠 */
#define BRIDGE_SLEEP_IDLE    1u   /* 浅睡（保持连接） */
#define BRIDGE_SLEEP_DEEP     2u   /* 深睡（断连） */

/* ---------------- 睡眠策略 ----------------
 *  AUTO   ：模块自行判闲休眠（浅睡随主循环空闲自动进行）
 *  MANUAL ：仅显式控制休眠 */
#define BRIDGE_SLEEP_POLICY_AUTO     0u
#define BRIDGE_SLEEP_POLICY_MANUAL   1u

/* ---------------- 返回码 ---------------- */
#define BRIDGE_OK                0
#define BRIDGE_ERR_BUSY         (-1)
#define BRIDGE_ERR_GAP          (-2)
#define BRIDGE_ERR_DUP          (-3)   /* HID 报文与上次相同，已抑制 */
#define BRIDGE_ERR_PARAM        (-4)
#define BRIDGE_ERR_STATE        (-5)
#define BRIDGE_ERR_VBUS         (-6)   /* VBUS 在场，拒绝无线模式 */
#define BRIDGE_ERR_UNSUPPORTED  (-7)
#define BRIDGE_ERR_IO           (-8)
#define BRIDGE_ERR_CRC          (-9)   /* 固件镜像 CRC 校验失败 */

/* ---------------- 键值规模 ---------------- */
#define BRIDGE_REPORT_KEYBOARD_LEN  8u
#define BRIDGE_REPORT_NKRO_LEN      16u
#define BRIDGE_REPORT_CONSUMER_LEN  2u
#define BRIDGE_REPORT_MOUSE_LEN     4u
#define BRIDGE_REPORT_SYSTEM_LEN    1u

/* NKRO 位图 bit n 对应 HID usage = n + BRIDGE_NKRO_USAGE_BASE */
#define BRIDGE_NKRO_USAGE_BASE      4u
#define BRIDGE_NKRO_MAX_KEYS        6u
#define BRIDGE_HID_ROLLOVER_ERROR   0x01u

/* ---------------- 射频通道编号（port_radio_* 的 mode 参数） ---------------- */
#define BRIDGE_RADIO_NONE   0u
#define BRIDGE_RADIO_BLE    1u
#define BRIDGE_RADIO_2G4    2u

/* ---------------- 无线综合状态（bridge_mode_wireless_state 返回值） ---------------- */
#define BRIDGE_WL_USB          0u   /* 有线 USB 模式（射频关） */
#define BRIDGE_WL_IDLE         1u   /* 无线空闲：非配对窗口且未连接 */
#define BRIDGE_WL_BLE_PAIRING  2u   /* BLE 配对窗口进行中 */
#define BRIDGE_WL_2G4_PAIRING  3u   /* 2.4G 配对窗口进行中 */
#define BRIDGE_WL_BLE_LINKED   4u   /* BLE 已连接 */
#define BRIDGE_WL_2G4_LINKED   5u   /* 2.4G 已连接 */
#define BRIDGE_WL_BLE_DISCONN  6u   /* BLE 已配对但当前无连接（重连中） */
#define BRIDGE_WL_2G4_DISCONN  7u   /* 2.4G 无连接 */
#define BRIDGE_WL_OTA          8u   /* OTA 升级中 */
#define BRIDGE_WL_SLEEP        9u   /* 休眠中 */

/* Boot 键盘报文可表达的 usage 上界（0x65 之后为多媒体/系统键） */
#define BRIDGE_BOOT_USAGE_MAX       0x65u

#endif /* BRIDGE_TYPES_H */
