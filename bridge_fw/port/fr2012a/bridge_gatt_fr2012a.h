/* FR2012A 私有桥 GATT 服务（键盘模组 ↔ 接收器）
 *
 * 服务 0xFFF0：
 *   0xFFF1  Write       接收器 → 模组（LED/电源短帧或私有控制封包）
 *   0xFFF2  Notify      模组 → 接收器（HID/配置/隧道封包）
 *
 * BRIDGE_RADIO_2G4 使用 BLE GATT 承载，不是 raw RF，也不另实现私有物理层。
 * SDK fast response 启用后最小间隔 1.25ms，否则 7.5ms；实际间隔由 GAP 协商。
 * 本层不解析协议，只传字节；TX CCCD 启用才算私有数据链路就绪。
 */
#ifndef BRIDGE_GATT_FR2012A_H
#define BRIDGE_GATT_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

#define BRIDGE_GATT_SVC_UUID   0xFFF0u
#define BRIDGE_GATT_RX_UUID    0xFFF1u
#define BRIDGE_GATT_TX_UUID    0xFFF2u

/* 单个 GATT 值最大 67B：最多 3B 私有头 + 64B 载荷，不是仅 payload 长度。
 * F0/00/HID 保留全部 HID 字节；F0/CFG/配置，F0/TUNNEL/kind/隧道载荷。
 * LED/电源下行短帧使用 01/02 首字节，不加 F0；本层不生成也不剥除这些头。 */
#define BRIDGE_GATT_PAYLOAD_MAX  67u
#define BRIDGE_FR_CONTROL_MAGIC 0xF0u

/* 栈就绪后清值/CCCD 缓冲并注册本地服务；无返回值，SDK 服务 ID 保存在实现中。 */
void bridge_gatt_init(void);

/* conidx 为 SDK 连接索引，up 为建立/撤销；撤销时设为 FF。
 * 每次同步链路均关闭通知资格，不能沿用前一连接的 CCCD 订阅。 */
void bridge_gatt_set_link(uint8_t conidx, bool up);

/* data 为完整私有帧，len 为 1~67 字节；模组向当前已订阅连接提交 FFF2 通知。
 * 返回 PARAM（空/超长）、STATE（未连接/未订阅）或 OK；OK 仅代表 SDK 提交，
 * SDK 通知接口返回 void，不提供对端接收、忙状态或空中完成确认。 */
int  bridge_gatt_notify(const uint8_t *data, uint8_t len);

#endif /* BRIDGE_GATT_FR2012A_H */
