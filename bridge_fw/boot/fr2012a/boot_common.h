/**
  ******************************************************************************
  * @file    boot_common.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   BOOT 公共接口与统一 BOOT v3 协议定义。
  *          接收器（USB HID）与模组（UART）共用同一套升级 API 与帧格式。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的常驻 BOOT 程序。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef FR_BOOT_COMMON_H
#define FR_BOOT_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include "layout.h"
#include "bridge_types.h"

/* ------------------------------ 升级流程接口 ------------------------------ */

/* Return BRIDGE_OK or BRIDGE_ERR_* from bridge_types.h. Flash must be initialized.
 * BEGIN/WRITE are sequential, word aligned; FINISH validates and persists READY.
 * RUN retries READY copy from sector zero, then hands off if APP is valid.
 * REQUEST persists recovery mode; caller resets after sending its ACK.
 * ABORT cannot cancel a committed READY (APP may already be partially copied). */
/* 所有接口返回 bridge_types.h 中的 BRIDGE_OK / BRIDGE_ERR_*；调用前 Flash 必须已初始化。
 * BEGIN/WRITE 只接受顺序写入且地址/长度均按 4 字节对齐；FINISH 校验镜像并落 READY。
 * RUN 会重试搬运 READY 镜像，APP 有效时才移交控制权。 */
int fr_boot_begin(uint32_t total);
int fr_boot_write(uint32_t off, const uint8_t *data, uint32_t len);
int fr_boot_finish(uint32_t crc);
int fr_boot_abort(void);
int fr_boot_request(void);
bool fr_boot_requested(void);
bool fr_boot_app_valid(void);
int fr_boot_copy(void);
void fr_boot_run(void);
void fr_boot_jump_app(void);
void fr_boot_reset(void);
uint32_t fr_boot_written(void);

/* ------------------------------ 统一 BOOT v3 协议 ------------------------------ */

/* ---- 统一 BOOT v3 协议（与模组 UART 指令帧一致） ----
 * 帧：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE（CRC覆盖VERSION..PAYLOAD）
 * 请求：TYPE=22 COMMAND，PAYLOAD=[cmd,param_len,params...]
 * 应答：TYPE=23 ACK，PAYLOAD=[22,req_seq,status]；查询另回 TYPE=20 STATUS。
 * 接收器 USB HID 与模组 UART 共用本文件中的解析、状态机与命令分发。
 */

/* ------------------------------ 帧类型与协议版本 ------------------------------ */

#define FR_BOOT_PROTO_VERSION      3u
#define FR_BOOT_TYPE_STATUS        0x20u
#define FR_BOOT_TYPE_COMMAND       0x22u
#define FR_BOOT_TYPE_ACK           0x23u
#define FR_BOOT_MAX_FRAME          74u
#define FR_BOOT_STATUS_MODE        5u  /* 与旧 GET_INFO 的 OTA 模式标识一致 */
#define FR_BOOT_LAYOUT_VERSION     1u
#define FR_BOOT_VERSION_MAJOR      0u
#define FR_BOOT_VERSION_MINOR      3u
#define FR_BOOT_VERSION_PATCH      0u

/* ------------------------------ 命令码 ------------------------------ */

#define FR_BOOT_CMD_ENTER_BOOT     0x08u
#define FR_BOOT_CMD_FW_BEGIN       0x21u
#define FR_BOOT_CMD_FW_DATA        0x22u
#define FR_BOOT_CMD_FW_END         0x23u
#define FR_BOOT_CMD_FW_ABORT       0x24u
#define FR_BOOT_CMD_GET_STATUS     0x38u

/* ------------------------------ 应答状态码 ------------------------------ */

#define FR_BOOT_ERR_OK             0u
#define FR_BOOT_ERR_BAD_CRC        1u
#define FR_BOOT_ERR_BAD_LENGTH     2u
#define FR_BOOT_ERR_UNSUPPORTED_VERSION 3u
#define FR_BOOT_ERR_UNKNOWN_TYPE   4u
#define FR_BOOT_ERR_ACK_TIMEOUT    5u
#define FR_BOOT_ERR_BUSY           6u
#define FR_BOOT_ERR_LINK_UNAVAILABLE 7u

/* ------------------------------ STATUS 负载布局 ------------------------------ */

#define FR_BOOT_STATUS_PAYLOAD_LEN 8u
/* STATUS 布局：mode(5), role(1/2), ver_major, ver_minor, ver_patch,
 *              chunk_max, app_valid, layout_version */

/* ------------------------------ 协议服务接口 ------------------------------ */

/* 帧发送回调：由各通道（USB HID / UART）实现，owner 为透传上下文。 */
typedef void (*fr_boot_tx_fn)(void *owner, const uint8_t *raw, uint16_t len);

/* ISR-safe receive: only enqueues bytes into a bounded ring; no flash/dispatch.
 * poll processes queued bytes, runs OTA/flash commands, and emits replies. */
/* 接收函数可在中断中调用，只入队不擦写 Flash；poll 在主循环中解析并执行命令、
 * 产生应答，避免长时间 Flash 操作阻塞中断。 */
void fr_boot_service_init(fr_boot_tx_fn tx, void *owner, uint8_t role_id, uint8_t chunk_max);
void fr_boot_service_receive(const uint8_t *data, uint16_t len);
void fr_boot_service_poll(void);
bool fr_boot_service_take_reset(void);

#endif
