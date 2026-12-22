/* 平台接口层（port）
 *
 * core/ 只依赖本头文件，不依赖任何 SDK。
 *   - 目标侧实现：port/fr2012a/bridge_port_fr2012a.c（FreqChip FR800x SDK）
 *   - 主机侧实现：test_host/port_host.c（用于 PC 上验证协议与状态机）
 */
#ifndef BRIDGE_PORT_H
#define BRIDGE_PORT_H

#include <stdint.h>
#include <stdbool.h>

/* ---------------- 时间 ---------------- */
uint32_t port_millis(void);
void     port_delay_ms(uint32_t ms);

/* ---------------- 非易失存储 ---------------- */
int      port_nv_read(uint16_t id, void *buf, uint16_t len);
int      port_nv_write(uint16_t id, const void *buf, uint16_t len);

/* ---------------- 射频（转发到 bridge_ble / bridge_rf24） ---------------- */
int      port_radio_init(uint8_t mode);
int      port_radio_deinit(uint8_t mode);
int      port_radio_send(uint8_t mode, const uint8_t *payload, uint8_t len);
bool     port_radio_is_connected(uint8_t mode);
uint8_t  port_radio_protocol_ver(uint8_t mode);
int      port_radio_pair_start(uint8_t mode);
/* 结束配对窗口（BLE 关广播 / 2.4G 停周期重发），幂等 */
int      port_radio_pair_stop(uint8_t mode);
/* 待连：进入常规无线模式时恢复可连性——BLE = 可连接不可发现广播（已配对主机
 * bond 掉线后直接重连）；2.4G = RX 常开无需动作，返回 OK。 */
int      port_radio_adv_resume(uint8_t mode);
int      port_radio_connect_profile(uint8_t mode, uint8_t profile);
int      port_radio_unpair(uint8_t mode, uint8_t profile);
int      port_radio_set_report_period_ms(uint8_t mode, uint16_t ms);
/* 2.4G/BLE 建链取证快照（仅诊断，24B，布局见 port/fr2012a/bridge_fr2012a_sdk.h
 * 的 sdk_rf24_diag）；未实现的平台返回 UNSUPPORTED。 */
int      port_radio_diag(uint8_t *out, uint8_t *out_len);

/* BLE HID 服务注册取证（仅诊断，32B，布局见 port/fr2012a/bridge_fr2012a_sdk.h
 * 的 port_hid_diag）：out[0]=注册返回值(0xFF=未调用)，随后 4 个 uint16(LE) 句柄
 * （服务/ReportMap/vendor IN/vendor OUT），out[9]=报表条数，out[10]=属性表项数，
 * out[11]=复位源，out[12]/out[13]=面包屑(prev/now)；
 * out[14..17]/out[18..21]/out[22..25] = 3 个 uint32(LE) 出站 notify 计数：
 * fail(HidDev_Report 失败) / retry_ok(延迟重发成功) / retry_drop(延迟重发仍失败)；
 * out[26]=最近断链 LL reason，out[27]=终止事件本地角色，
 * out[28..29]=已建立累计次数，out[30..31]=已终止累计次数（均 16 位 LE）。
 * 仅键盘侧有意义；Dongle 侧返回 BRIDGE_OK + 全 0/0xFF。 */
int      port_hid_diag(uint8_t *out, uint8_t *out_len);

/* BLE 多主机槽绑定状态（CMD_GET_BLE_SLOTS）：
 *   out[0..3] = Profile 1..4 是否已存有效绑定（1 = 已绑定 / 0 = 空）
 *   out[4]    = 最近活跃 Profile（1..4），0 = 无
 * 仅键盘侧支持；Dongle 无 BLE 主机绑定，返回 BRIDGE_ERR_UNSUPPORTED。 */
int      port_ble_slots(uint8_t out[5]);

/* ---------------- 透传通道（借鉴市售模组 0x88/0x89） ----------------
 * kind = BRIDGE_TUNNEL_USB / BRIDGE_TUNNEL_BLE。
 * 板级决定出口：键盘侧经射频送到 Dongle/手机；Dongle 侧经 USB 送给上位机。 */
int      port_tunnel_send(uint8_t kind, const uint8_t *payload, uint8_t len);

/* ---------------- HID（接收器 → 主机） ----------------
 * 断链 / 切模式 / USB 复位前由 core 调用：所有报表类型各推一帧全 0，防主机卡键。
 * 键盘侧无此方向（其 HID 走射频），实现为空。 */
void     port_hid_release_all(void);

/* ---------------- 名称 / USB 标识 ----------------
 * target = BRIDGE_NAME_TARGET_*。本板无法生效的 target 返回 BRIDGE_ERR_UNSUPPORTED。 */
int      port_set_name(uint8_t target, const uint8_t *name, uint8_t len);
int      port_set_usb_ids(uint16_t vid, uint16_t pid);

/* 本板是否为 USB 接收器（Dongle） */
bool     port_is_dongle(void);

/* ---------------- 芯片信息 / SRRC 定频 ---------------- */
int      port_chip_get_mac(uint8_t mac[6]);
int      port_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power);

/* ---------------- 固件升级（接收器 USB HID OTA，WCH IAP 分区） ----------------
 * 由 core/bridge_ota.c 状态机驱动（接收器经 USB HID 收包写 Stage）。
 * 无常驻 BOOT 的平台（fr2012a v1）port_fw_begin 返回 UNSUPPORTED。 */
int      port_fw_begin(uint32_t total_len);                       /* 校验长度、准备暂存区 */
int      port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len); /* 顺序写（4 对齐） */
void     port_fw_finish(uint32_t crc);   /* 写升级标志（IAP）+ 复位，正常不复返 */
void     port_fw_abort(void);            /* 放弃（暂存区残留由下次 begin 覆盖） */

/* ---------------- 日志（独立 UART，仅 TX） ---------------- */
void     port_log_write(const char *s, uint16_t len);

/* ---------------- GPIO ---------------- */
void     port_gpio_init(void);
void     port_gpio_set_wake(bool active);
/* 链路指示：LED_STAT */
void     port_gpio_set_link(bool connected);

/* ---------------- 电源 / 检测 ----------------
 * 本板不接电池 ADC 与充电检测线：电量百分比与充电状态只由
 * bridge_power_set_external() 输入（见 core/bridge_power.c）。 */
bool     port_vbus_present(void);

/* ---------------- 系统控制 ---------------- */
void     port_enter_bootloader(void);
void     port_reset(void);
void     port_on_leds(uint8_t led_state);

#endif /* BRIDGE_PORT_H */
