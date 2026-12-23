#ifndef LINK_CONTROLLER_H
#define LINK_CONTROLLER_H

#include "link_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 启动分三步走，因为持久化的模式决定了要注册哪一套 GATT 服务：
 *   1. link_controller_load_config() —— 从 flash 恢复模式/通道/意图
 *   2. <按 ctx->device.mode 注册服务，此时模式已经恢复好>
 *   3. link_controller_start()       —— 打开第一个广播窗口
 */
bool link_controller_load_config(link_context_t *ctx);
bool link_controller_start(link_context_t *ctx);
void link_controller_derive_ble_address(link_context_t *ctx, uint8_t out_address[6]);
void link_controller_set_addr_gen(link_context_t *ctx, uint8_t channel, uint8_t generation);
uint8_t link_controller_get_addr_gen(const link_context_t *ctx, uint8_t channel);
bool link_controller_start_advertising(link_context_t *ctx);
bool link_controller_stop_advertising(link_context_t *ctx);
bool link_controller_disconnect(link_context_t *ctx);
bool link_controller_enter_usb_mode(link_context_t *ctx);
bool link_controller_enter_deep_sleep(link_context_t *ctx);
bool link_controller_wake_from_deep_sleep(link_context_t *ctx);
void link_controller_on_gap_event(link_context_t *ctx, const link_gap_event_t *event);
bool link_controller_handle_command(link_context_t *ctx, const protocol_v2_frame_t *frame);
bool link_controller_forward_usb_config(link_context_t *ctx, const protocol_v2_frame_t *frame);
bool link_controller_set_usb_auto_sync(link_context_t *ctx, bool enabled);
void link_controller_usb_config_ack(link_context_t *ctx, const protocol_v2_frame_t *frame);
bool link_controller_send_hid_report(link_context_t *ctx, uint8_t report_id,
                                     const uint8_t *data, uint16_t length);
bool link_controller_release_all_reports(link_context_t *ctx);
bool link_controller_report_battery(link_context_t *ctx, uint8_t percent);
void link_controller_flush_battery_report(link_context_t *ctx);
void link_controller_on_tx_complete(link_context_t *ctx);
void link_controller_tick(link_context_t *ctx, uint32_t now_ms);

#endif
