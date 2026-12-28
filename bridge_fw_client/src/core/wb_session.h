/* 通用无线会话层：FIFO、模式/槽位切换、STATUS 缓存与 RAW。
 *
 * 本层不认识任何模组命令字：所有编码都经 module/ 的能力表转交，
 * 因此换三模模组只需改选驱动，键盘与上层逻辑不动。
 * OFFLINE 保持 UART 可恢复，不进入模块或主控深睡。
 */
#pragma once
#include <stdint.h>
#include <stdbool.h>

#include "wb_types.h"
#include "wb_frame.h"
#include "wb_board.h"

/* 初始化必须在QMK安装USB主机驱动之后；可在housekeeping首次调用。 */
void wb_init(void);
void wb_task(void);

/* 硬断电边界：本地切回 USB、尽力释放旧主机并丢弃所有在途事务。
 * power_on 必须由板级上电稳定后调用，重启 UART 并恢复模式和槽位。 */
void wb_session_power_off(void);
void wb_session_power_on(uint8_t mode, uint8_t profile);

/* 逻辑请求入口：按模组能力表编码；返回是否已入队。
 * 拒绝计入 wb_command_dropped，调用方可重试。 */
bool wb_request(wb_req_t req, const uint8_t *arg, uint8_t arglen);

/* 兼容旧命令通道：直接给定本模组命令字（仅旧代码/调试使用）。
 * TYPE_COMMAND载荷为[cmd,param_len,params]；拒绝有计数，bool接口可重试。 */
void wb_cmd(uint8_t cmd, const uint8_t payload[], uint8_t len);
bool wb_cmd_enqueue(uint8_t cmd, const uint8_t payload[], uint8_t len);

/* 发送队列空闲（无待发/待确认帧且无在途模式切换），供深睡等时序判断。 */
bool wb_tx_idle(void);
/* 运行时设置空闲自动 OFFLINE 超时（毫秒）；0 禁用，默认 WB_IDLE_SLEEP_MS。 */
void wb_set_idle_offline_ms(uint32_t ms);
/* 退出内部空闲 OFFLINE 并刷新活动计时（应用层唤醒用）。 */
void wb_resume(void);
/* 是否已收到过至少一帧合法 STATUS。 */
bool wb_has_status(void);
/* 无 USB 时优先使用的无线模式（WB_MODE_BLE / WB_MODE_2G4），默认 BLE。 */
void wb_set_hw_wireless_mode(uint8_t mode);
/* 返回FIFO接受的报告字节数；拒绝返回0并计数。 */
uint16_t wb_tx_hid(wb_hid_t kind, const uint8_t payload[], uint8_t len);
uint16_t wb_tx_raw(const uint8_t payload[], uint8_t len);
#if !defined(WB_DIAG_STATS) || WB_DIAG_STATS
extern volatile uint32_t wb_tx_overflow, wb_raw_dropped;
extern volatile uint32_t wb_hid_dropped, wb_command_dropped;
#endif
/* 永久拒绝时保留队首并停发；模块回STATUS后自动解除并以原序号重试。
 * 连续WB_ERR_MAX_REPEAT次被拒置wb_tx_blocked，仍不丢帧。 */
extern volatile uint8_t wb_tx_error;
extern volatile uint8_t wb_tx_blocked, wb_comm_lost;
#if !defined(WB_DIAG_STATS) || WB_DIAG_STATS
extern volatile uint32_t wb_tx_recoveries, wb_tx_busy, wb_tx_rejected;
extern volatile uint16_t wb_hw_resets;
#endif
void wb_on_frame(const wb_frame_t *f);

/* 最近STATUS与本地电量采样缓存。 */
uint8_t wb_mode(void); /* 切换确认前返回旧模式 */
bool wb_mode_switching(void); /* SET_MODE待确认，或无线目标尚未通过fresh状态屏障 */
bool wb_linked(void);
uint8_t wb_wl(void);
uint8_t wb_led(void);
uint16_t wb_batt_mv(void);
uint8_t wb_batt_pct(void);
bool wb_batt_charging(void);
bool wb_batt_low(void);
bool wb_batt_crit(void);
bool wb_host_awake(void);
bool wb_usb_wireless(void);
uint8_t wb_profile(void); /* 公开槽1..3 */
bool wb_sleep_countdown(uint32_t *remaining_ms);

void wb_mode_request(uint8_t mode);
void wb_profile_request(uint8_t profile);
void wb_profile_next(void);
void wb_profile_prev(void);
/* CLEAR清除全部bond，并非仅当前槽；各槽单独配对请切槽后调用wb_pair。 */
void wb_profile_unpair(void);
void wb_pair(void);

/* 接收器USB标识配置：经模组缓存并在配对后按wb_set_usb_auto_sync同步。
 * 文本为1..21字节可打印ASCII且不能全空格；失败返回false并计入wb_command_dropped。 */
bool wb_set_usb_name(const char *name, uint8_t len);
bool wb_set_usb_ids(uint16_t vid, uint16_t pid);
bool wb_set_usb_manufacturer(const char *name, uint8_t len);
bool wb_set_usb_auto_sync(bool enabled);

