/* FR2012A 端口内部接口：BLE / USB 适配层 → core 的上抛入口。
 *
 * 与 port/ch58x/bridge_ch58x.h 同构（仅芯片相关部分不同）：
 *   射频事件与数据都由 BLE 回调（任务上下文）经这里交给 core，
 *   避免 core 反向依赖任何厂商头文件。
 */
#ifndef BRIDGE_FR2012A_H
#define BRIDGE_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

#include "bridge_config.h"

/* ---------------- 连接状态（BLE 适配层维护，port 层查询） ---------------- */
/* BLE 任务上下文以 on 更新连接缓存；无返回值，不触发 core 事件或 GPIO 更新。 */
void bridge_fr2012a_set_connected(bool on);
/* 无参数；返回缓存连接状态，不重新查询 SDK 或确认私有 GATT 订阅就绪。 */
bool bridge_fr2012a_connected(void);

/* ---------------- 射频事件 / 数据入口（BLE 回调上下文） ---------------- */
/* evt 取值 BRIDGE_RADIO_EVT_*（见 bridge_mode.h）；只转交连接、配对成功、
 * 断链、配对失败给 core 状态机，其它值忽略；BLE 任务上下文，无返回值。 */
void bridge_fr2012a_radio_evt(uint8_t evt);

/* BLE 任务回调处理 payload 的 len 字节，空输入忽略，无返回值，不在 ISR 调用。
 * 接收器将键盘 HID 报文复制提交 USB HID 队列，失败记日志；
 * 键盘仅接收 1B 主机 Output LED 位图并生成回 SK32 的事件，其它长度忽略。 */
void bridge_fr2012a_hid_in(const uint8_t *payload, uint8_t len);

/* 私有桥 GATT（FFF0 服务，FFF1 写入/FFF2 通知）任务回调；payload 为收到的数据，
 * len 单位 B，空输入忽略，无返回值；会调用 core/USB 业务，不在 ISR 调用。
 * [F0][00][HID]：仅接收器转 USB HID；[F0][CFG][命令][参数]：仅接收器应用远端配置；
 * [F0][TUNNEL][kind][载荷]：校验类型/长度，接收器 USB 类型送 EP3，其余上抛隧道事件。
 * 已识别上述封包即结束分流；其它数据在接收器兼容旧 HID，键盘兼容旧下行
 * [01][leds] / [02][host_power]，非零 host_power 更新为主机唤醒状态。 */
void bridge_fr2012a_link_rx(const uint8_t *payload, uint8_t len);

#endif /* BRIDGE_FR2012A_H */
