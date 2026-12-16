/* FR2012A BLE 射频适配层（键盘模组 / 接收器共用）
 *
 * 与 CH58x 的对应关系：
 *   bridge_ch58x_sdk.c 的 sdk_ble_*   → 本文件 bridge_fr_ble_*
 *   bridge_radio_ch58x.c 的 2.4G 通路 → 本文件私有 GATT 链路（0xFFF0）
 *
 * 角色差异（BRIDGE_BOARD_IS_DONGLE）：
 *   键盘模组：BLE 外设（HOGP + 私有桥服务），可连接主机或接收器；
 *   接收器  ：BLE 主机（GATT client），扫描并连接模组，收 HID 报文转 USB。
 * 私有 2G4 不是 raw RF：SDK fast response 启用时最小间隔 1.25ms，
 * 否则使用标准 BLE 的 7.5ms；参数请求成功不代表对端已接受协商。
 */
#ifndef BRIDGE_BLE_FR2012A_H
#define BRIDGE_BLE_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

/* 协议栈初始化后注册 GAP 回调、安全参数、名称及本角色的 HOGP 服务/私有客户端。 */
void bridge_fr_ble_init(void);

/* radio 为 BRIDGE_RADIO_BLE/BRIDGE_RADIO_2G4；返回 OK 或 PARAM。
 * 启动是异步的：先排空旧连接/广播结束事件，再由 poll 广播或扫描。 */
int  bridge_fr_ble_start(uint8_t radio);
/* 停止当前模式并发起异步断链；立即撤销上层连接状态，不清除绑定。 */
void bridge_fr_ble_stop(void);

/* 返回是否存在当前活动连接索引；不保证私有 CCCD 已订阅或 HOGP 可通知。 */
bool bridge_fr_ble_is_connected(void);

/* payload 为不含 Report ID 的 HID 数据，len 单位字节。
 * 模组 BLE 模式按长度选 HOGP；私有链路加 F0/00 头，保留 NKRO 全部字节。
 * 返回 OK（仅提交）、PARAM、STATE、UNSUPPORTED 或 HOGP 提交接口结果。 */
int  bridge_fr_ble_send(const uint8_t *payload, uint8_t len);

/* 私有下行 [01, leds]：leds 为主机 LED 位图；返回 control_send 的结果。 */
int  bridge_fr_ble_send_led(uint8_t leds);
/* 私有下行 [02, state]：state 为上层主机电源状态原值；返回 control_send 的结果。 */
int  bridge_fr_ble_send_host_power(uint8_t state);

/* profile 为 1~4；BLE 模组切换身份槽并重连，2G4 仅启动私有链路。
 * 返回 OK、PARAM 或 UNSUPPORTED（接收器不支持 BLE 主机槽）。 */
int bridge_fr_ble_connect_profile(uint8_t radio, uint8_t profile);
/* profile 为 1~4 或 FF（全部）；BLE 删除身份槽和 SDK 密钥，返回 NV 写入结果，
 * 或 PARAM/IO/UNSUPPORTED；2G4 仅删除已知私有对端的非共享密钥并重启。 */
int bridge_fr_ble_unpair_profile(uint8_t radio, uint8_t profile);
/* 结束指定 radio 的配对窗口并按原启动状态恢复；模式不匹配时无操作。
 * 返回 OK 或 PARAM，不清除已有绑定。 */
int bridge_fr_ble_pair_stop(uint8_t radio);
/* out 至少 5 字节：前四项为身份且 SDK 密钥均有效的槽标志，末项为最近槽号
 * （1~4，0 表示无有效最近槽）；返回 OK/PARAM/UNSUPPORTED。 */
int bridge_fr_ble_slots(uint8_t out[5]);
/* out 至少 24 字节，out_len 写入 24；诊断计数为提交而非空中完成，
 * 多字节字段小端，未知字段填零；返回 OK/PARAM。 */
int bridge_fr_ble_radio_diag(uint8_t *out, uint8_t *out_len);
/* out 至少 32 字节，out_len 写入 32；含注册结果、通知失败及断链计数，
 * 无公开 ATT 句柄的位置填 FF；返回 OK/PARAM。 */
int bridge_fr_ble_hid_diag(uint8_t *out, uint8_t *out_len);
/* data 是已封装的私有帧，len 为 1~67 字节；接收器写 FFF1，模组通知 FFF2。
 * 返回 OK（SDK void 接口仅确认提交）、PARAM 或 STATE（未连接/未订阅/退役中）。 */
int bridge_fr_ble_control_send(const uint8_t *data, uint8_t len);
/* conidx 为当前 SDK 连接索引；服务端 CCCD 启用或客户端订阅成功后调用。
 * 仅私有模式且非退役连接才能上报配对/连接成功，不能由 LL 连接事件替代。 */
void bridge_fr_ble_private_ready(uint8_t conidx);

/* 重启当前模式进入配对窗口，不清 SDK 绑定；BLE 等身份/IRK/NV 确认，
 * 私有模式等 TX CCCD ready 后才上报成功。 */
void bridge_fr_ble_pair_start(void);
/* 删除当前 BLE 槽；兼容无返回值入口，内部错误不向调用者返回。 */
void bridge_fr_ble_unpair(void);

/* ms 为整数毫秒，向下换算为 1.25ms 单位并夹到硬件下限~4s。
 * 未连接时保存请求供下次调优；已连接时发起协商，返回 OK，不保证被对端接受。
 * fast response 启用时下限 1.25ms，否则 7.5ms。 */
int  bridge_fr_ble_set_interval_ms(uint16_t ms);

/* name 为名称字节串（不要求 NUL），len 为字节数，截到 BRIDGE_NAME_MAX。
 * 空输入无操作；更新 GAP 名称，模组空闲时等待广播结束再重启，不写 NV。 */
void bridge_fr_ble_set_name(const uint8_t *name, uint8_t len);

/* 主循环非阻塞服务：排空旧链路后重启、接收器每秒重扫、模组确认绑定及写身份 NV。 */
void bridge_fr_ble_poll(void);

#endif /* BRIDGE_BLE_FR2012A_H */
