/* FR2012A 接收器（Dongle）USB HID 适配层
 *
 * 厂商 USB 设备栈（port/fr2012a/usb/）是复合 HID：
 *   EP1 鼠标 / EP2 键盘(NKRO位图) / EP3 raw输入及VIA输出 / EP4 bridge响应
 * 本层的 HID/状态/标识职责：
 *   1. 鼠标送EP1，键盘/系统/消费者按报表ID送EP2；
 *   2. 把主机下发的 LED / 挂起状态经桥链路回传给键盘模组；
 *   3. 运行时替换 USB 标识（VID/PID + 产品名 + 厂商名串）并请求重枚举；
 *   4. EP3 OUT 分类 raw/VIA，主循环走无线；EP4 IN 独立排队返回桥响应。
 * 除 receive 是 USB ISR 入口外，发送/配置/poll 接口均由主循环串行调用。
 *
 * 标识来源：core 的 bridge_cfg（由 SK32 的 CMD_SET_USB_ID / CMD_SET_NAME 写入 NV）。
 * 厂商 USB 栈用 usbdev_get_dev_desc()/usbdev_get_string_Product() 注册描述符指针，
 * 因此这里只需换成自己的可写缓冲，再拉低/拉高 D+ 上拉触发重新枚举。
 */
#ifndef BRIDGE_USB_FR2012A_H
#define BRIDGE_USB_FR2012A_H

#include <stdint.h>
#include <stdbool.h>

/* 启动入口：初始化队列、硬件和描述符后连 USB；无参数/返回，不等待枚举。 */
void bridge_usb_fr2012a_init(void);
/* 主循环周期推进 USB/VIA 并回传 LED/电源状态；无参数/返回，不可在 ISR 调用。 */
void bridge_usb_fr2012a_poll(void);

/* EP3 OUT的ISR入口：raw连续帧喂core parser，VIA32B入4槽队列。
 * raw续包优先，按LEN去末包padding；半帧空闲超时与core一致（5ms）。
 * VIA允许64B报表后32B补零；满队列丢新包，主循环才发无线。
 * data 指向当前包，len 为 1..64B；无返回值，参数非法直接忽略。 */
void bridge_usb_fr2012a_receive(const uint8_t *data, uint16_t len);

/* 主循环发送 payload，len 单位 B：鼠标4、6KRO键盘8、NKRO16、消费者2、系统1。
 * 返回 PARAM/UNSUPPORTED/STATE/BUSY 或 OK；数据返回前复制，可立即复用缓冲。 */
/* HID按到达顺序复制进8槽持久队列，poll提交，满队列返回BUSY。
 * 未配置返回STATE；挂起时仍入队用于触发远程唤醒；OK仅表示已接受，不能视作PC已收到。 */
int  bridge_usb_fr2012a_send(const uint8_t *payload, uint8_t len);

/* PC bridge响应 -> EP4 IN，仅主循环调用；write接收完整编码帧，最大72B。
 * 整帧原子入队，超过64B拆为两个报告，只有末包补零。
 * PC必须按LEN重组连续字节流，不能按USB报告边界解析帧。
 * OK仅表示持久异步队列已接受；满队列返回BUSY，挂起/未枚举返回STATE。
 * tx_busy包含排队、在飞和挂起/未枚举状态。
 * flush最多轮询100ms，不丢弃未发送数据。 */
/* data 包含 AA55/LEN/头字段/载荷/CRC，len=8..72B；无效帧形状返回 PARAM。 */
int  bridge_usb_fr2012a_write(const uint8_t *data, uint16_t len);
/* 无参数；true 含总线不可用、EP4 排队和 FIFO 在飞，不检查 EP1/2/3。 */
bool bridge_usb_fr2012a_tx_busy(void);
/* 无参数/返回；保持中断可运行，最多等 100ms，退出不代表交付成功。 */
void bridge_usb_fr2012a_tx_flush(void);

/* 无线VIA/raw载荷 -> EP3 IN，与PC bridge响应分离。
 * 主循环调用，payload 非空，len=1..32B，补零至本设备64B报告。
 * 返回 PARAM/STATE/BUSY 或 OK（只表示复制到异步队列）。 */
int  bridge_usb_fr2012a_tunnel_send(const uint8_t *payload, uint8_t len);

/* 主循环改 16 位非零 VID/PID；NV 由 core 负责，返回 PARAM 或 OK。
 * 断开 D+ 100ms 再连接；OK 仅表示已请求重枚举，不等待主机完成。 */
int  bridge_usb_fr2012a_set_ids(uint16_t vid, uint16_t pid);
/* name 为非空单字节名称，len>0，单位 B，超 BRIDGE_NAME_MAX 截断；返回 PARAM/OK。
 * 按字节扩为 UTF-16LE、不解码 UTF-8；不写 NV，同样请求重枚举。 */
int  bridge_usb_fr2012a_set_name(const uint8_t *name, uint8_t len);
/* 厂商名：语义同 set_name，替换 Manufacturer String 描述符并请求重枚举。 */
int  bridge_usb_fr2012a_set_manufacturer(const uint8_t *name, uint8_t len);

/* ---- V2 兼容接口（旧调用点沿用）---- */
/* rid 由新栈按 len 推导，本入口只做签名兼容。 */
int  bridge_usb_fr2012a_send_report(uint8_t rid, const uint8_t *payload, uint8_t len);
/* 无线 raw/VIA 回送主机：等价 EP3 IN 透传。 */
int  bridge_usb_fr2012a_raw_in(const uint8_t *payload, uint8_t len);
/* 无线断链：主机侧全键释放。 */
void bridge_usb_fr2012a_link_disconnected(void);
/* 断链/切模式/复位前的主机侧全键释放（RID1..5 各发一帧全零）。 */
void port_hid_release_all(void);

#endif /* BRIDGE_USB_FR2012A_H */
