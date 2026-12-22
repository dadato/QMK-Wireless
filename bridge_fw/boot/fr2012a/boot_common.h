#ifndef FR_BOOT_COMMON_H
#define FR_BOOT_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include "layout.h"
#include "bridge_types.h"

/* Return BRIDGE_OK or BRIDGE_ERR_* from bridge_types.h. Flash must be initialized.
 * BEGIN/WRITE are sequential, word aligned; FINISH validates and persists READY.
 * RUN retries READY copy from sector zero, then hands off if APP is valid.
 * REQUEST persists recovery mode; caller resets after sending its ACK.
 * ABORT cannot cancel a committed READY (APP may already be partially copied). */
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

/* ---- 统一 BOOT v3 协议（与模组 UART 指令帧一致） ----
 * 帧：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE（CRC覆盖VERSION..PAYLOAD）
 * 请求：TYPE=22 COMMAND，PAYLOAD=[cmd,param_len,params...]
 * 应答：TYPE=23 ACK，PAYLOAD=[22,req_seq,status]；查询另回 TYPE=20 STATUS。
 * 接收器 USB HID 与模组 UART 共用本文件中的解析、状态机与命令分发。
 */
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

#define FR_BOOT_CMD_ENTER_BOOT     0x08u
#define FR_BOOT_CMD_FW_BEGIN       0x21u
#define FR_BOOT_CMD_FW_DATA        0x22u
#define FR_BOOT_CMD_FW_END         0x23u
#define FR_BOOT_CMD_FW_ABORT       0x24u
#define FR_BOOT_CMD_GET_STATUS     0x38u

#define FR_BOOT_ERR_OK             0u
#define FR_BOOT_ERR_BAD_CRC        1u
#define FR_BOOT_ERR_BAD_LENGTH     2u
#define FR_BOOT_ERR_UNSUPPORTED_VERSION 3u
#define FR_BOOT_ERR_UNKNOWN_TYPE   4u
#define FR_BOOT_ERR_ACK_TIMEOUT    5u
#define FR_BOOT_ERR_BUSY           6u
#define FR_BOOT_ERR_LINK_UNAVAILABLE 7u

#define FR_BOOT_STATUS_PAYLOAD_LEN 8u
/* STATUS 布局：mode(5), role(1/2), ver_major, ver_minor, ver_patch,
 *              chunk_max, app_valid, layout_version */

typedef void (*fr_boot_tx_fn)(void *owner, const uint8_t *raw, uint16_t len);

/* ISR-safe receive: only enqueues bytes into a bounded ring; no flash/dispatch.
 * poll processes queued bytes, runs OTA/flash commands, and emits replies. */
void fr_boot_service_init(fr_boot_tx_fn tx, void *owner, uint8_t role_id, uint8_t chunk_max);
void fr_boot_service_receive(const uint8_t *data, uint16_t len);
void fr_boot_service_poll(void);
bool fr_boot_service_take_reset(void);

#endif
