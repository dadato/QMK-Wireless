/**
  ******************************************************************************
  * @file    link_controller.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   无线链路控制器对外接口。
  *          负责模式/通道切换、广播与连接管理、HID 报表转发、USB 配置下发、
  *          电量上报以及射频测试等与无线状态机相关的全部动作。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef LINK_CONTROLLER_H
#define LINK_CONTROLLER_H

#include "link_context.h"
#include "protocol_v2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------ 启动与地址 ------------------------------ */

/*
 * 启动分三步走，因为持久化的模式决定了要注册哪一套 GATT 服务：
 *   1. link_controller_load_config() —— 从 flash 恢复模式/通道/意图
 *   2. <按 ctx->device.mode 注册服务，此时模式已经恢复好>
 *   3. link_controller_start()       —— 打开第一个广播窗口
 */
bool link_controller_load_config(link_context_t *ctx);          /*!< 第一步：从 Flash 恢复模式/通道/意图 */
bool link_controller_start(link_context_t *ctx);                /*!< 第三步：打开第一个广播窗口 */
void link_controller_derive_ble_address(link_context_t *ctx, uint8_t out_address[6]);  /*!< 推导当前通道的广播地址 */
void link_controller_set_addr_gen(link_context_t *ctx, uint8_t channel, uint8_t generation);  /*!< 设置通道地址代数 */
uint8_t link_controller_get_addr_gen(const link_context_t *ctx, uint8_t channel);  /*!< 读取通道地址代数 */

/* ------------------------------ 广播与连接 ------------------------------ */

bool link_controller_start_advertising(link_context_t *ctx);    /*!< 按当前意图开始广播 */
bool link_controller_stop_advertising(link_context_t *ctx);     /*!< 停止广播 */
bool link_controller_disconnect(link_context_t *ctx);           /*!< 断开设当前连接 */

/* ------------------------------ 模式与低功耗 ------------------------------ */

bool link_controller_enter_usb_mode(link_context_t *ctx);       /*!< 切换到 USB 直连模式 */
bool link_controller_enter_deep_sleep(link_context_t *ctx);     /*!< 完成入睡前准备（停广播/断连） */
bool link_controller_wake_from_deep_sleep(link_context_t *ctx); /*!< 唤醒后重建链路状态 */

/* ------------------------------ 事件与命令 ------------------------------ */

void link_controller_on_gap_event(link_context_t *ctx, const link_gap_event_t *event);  /*!< 处理归一化 GAP 事件 */
bool link_controller_handle_command(link_context_t *ctx, const protocol_v2_frame_t *frame);  /*!< 处理无线相关命令 */
bool link_controller_forward_usb_config(link_context_t *ctx, const protocol_v2_frame_t *frame);  /*!< 把 USB 配置转发给接收器 */
bool link_controller_set_usb_auto_sync(link_context_t *ctx, bool enabled);  /*!< 开关配对后自动同步 */
void link_controller_usb_config_ack(link_context_t *ctx, const protocol_v2_frame_t *frame);  /*!< 处理 USB 配置同步应答 */

/* ------------------------------ 数据通路 ------------------------------ */

bool link_controller_send_hid_report(link_context_t *ctx, uint8_t report_id,
                                     const uint8_t *data, uint16_t length);  /*!< 发送 HID 报表（忙时入队） */
bool link_controller_release_all_reports(link_context_t *ctx);   /*!< 清空待发报表队列 */
bool link_controller_report_battery(link_context_t *ctx, uint8_t percent);  /*!< 排队一次电量上报 */
void link_controller_flush_battery_report(link_context_t *ctx);  /*!< 冲掉待发的电量上报 */
void link_controller_on_tx_complete(link_context_t *ctx);        /*!< 发送完成回调：归还信用并续发 */
void link_controller_tick(link_context_t *ctx, uint32_t now_ms); /*!< 周期节拍：超时、重试与延迟动作 */

#endif
