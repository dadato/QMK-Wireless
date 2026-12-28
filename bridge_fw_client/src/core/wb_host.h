/* 转发无线HID报告的QMK主机驱动。 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* 切换USB/无线主机驱动，只改变HID路径，不影响USB枚举。 */
void wb_host_use_wireless(bool on);

bool wb_host_is_wireless(void);
void wb_host_begin_startup(void);
void wb_host_end_startup(void);
bool wb_host_starting(void);

/* 主循环调用：每次至多尝试补发一份报告，不等待会话ACK。 */
void wb_host_task(void);
/* 模式/槽切换前调用：清理旧链路积压，不发送释放、不清诊断计数。 */
void wb_host_clear_pending(void);

#if !defined(WB_DIAG_STATS) || WB_DIAG_STATS
/* RAW缓存满/长度非法的实际拒绝数；会话暂时拒绝不计入此项。 */
extern uint32_t wb_host_raw_rejected;
/* 鼠标累计位移达到int32边界的饱和次数。 */
extern uint32_t wb_host_mouse_overflow;
#endif
#ifdef RAW_ENABLE
/* 调用VIA时临时绑定无线驱动，回复仍经UART；会话层拒绝USB模式旧RAW。 */
void wb_host_raw_receive(uint8_t *data, uint8_t len);
#endif
