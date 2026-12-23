/**
  ******************************************************************************
  * @file    bridge_usb_fr2012a.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 接收器（Dongle）USB HID 适配层对外接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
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
/* ------------------------------ 生命周期 ------------------------------ */
/**
  * @fn      bridge_usb_fr2012a_init
  * @brief   初始化 USB 队列、硬件与描述符，随后连接主机。
  * @param   None
  * @retval  None
  */
void bridge_usb_fr2012a_init(void);
/* 主循环周期推进 USB/VIA 并回传 LED/电源状态；无参数/返回，不可在 ISR 调用。 */
/**
  * @fn      bridge_usb_fr2012a_poll
  * @brief   主循环周期推进 USB/VIA 收发并回传 LED/电源状态。
  * @param   None
  * @retval  None
  * @note    不可在 ISR 上下文调用。
  */
void bridge_usb_fr2012a_poll(void);

/* EP3 OUT的ISR入口：raw连续帧喂core parser，VIA32B入4槽队列。
 * raw续包优先，按LEN去末包padding；半帧空闲超时与core一致（5ms）。
 * VIA允许64B报表后32B补零；满队列丢新包，主循环才发无线。
 * data 指向当前包，len 为 1..64B；无返回值，参数非法直接忽略。 */
/* -------------------------- EP3 OUT 接收 -------------------------- */
/**
  * @fn      bridge_usb_fr2012a_receive
  * @brief   EP3 OUT 的 ISR 入口，把 raw 连续帧喂给 core 解析器，并把 VIA 32B 报表入队。
  * @param   data: 当前 USB 包数据首地址
  * @param   len: 包长度，单位字节，范围 1..64
  * @retval  None
  * @note    参数非法直接忽略；满队列丢新包，无线发送只能在主循环进行。
  */
void bridge_usb_fr2012a_receive(const uint8_t *data, uint16_t len);

/* 主循环发送 payload，len 单位 B：鼠标4、6KRO键盘8、NKRO16、消费者2、系统1。
 * 返回 PARAM/UNSUPPORTED/STATE/BUSY 或 OK；数据返回前复制，可立即复用缓冲。 */
/* HID按到达顺序复制进8槽持久队列，poll提交，满队列返回BUSY。
 * 未配置返回STATE；挂起时仍入队用于触发远程唤醒；OK仅表示已接受，不能视作PC已收到。 */
/* ------------------------------- HID 发送 ------------------------------- */
/**
  * @fn      bridge_usb_fr2012a_send
  * @brief   主循环把一份无线 HID 报表按长度分类后交给 USB 队列发送。
  * @param   payload: 无线侧报表首地址，返回前即完成复制，可立即复用缓冲
  * @param   len: 报表长度，单位字节（鼠标 4 / 6KRO 键盘 8 / NKRO 16 / 消费者 2 / 系统 1）
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_UNSUPPORTED / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    挂起时仍入队以触发远程唤醒；BRIDGE_OK 仅表示已接受，不代表主机已收到。
  */
int  bridge_usb_fr2012a_send(const uint8_t *payload, uint8_t len);

/* PC bridge响应 -> EP4 IN，仅主循环调用；write接收完整编码帧，最大72B。
 * 整帧原子入队，超过64B拆为两个报告，只有末包补零。
 * PC必须按LEN重组连续字节流，不能按USB报告边界解析帧。
 * OK仅表示持久异步队列已接受；满队列返回BUSY，挂起/未枚举返回STATE。
 * tx_busy包含排队、在飞和挂起/未枚举状态。
 * flush最多轮询100ms，不丢弃未发送数据。 */
/* data 包含 AA55/LEN/头字段/载荷/CRC，len=8..72B；无效帧形状返回 PARAM。 */
/* ---------------------------- EP4 桥响应通道 ---------------------------- */
/**
  * @fn      bridge_usb_fr2012a_write
  * @brief   把 PC 请求的桥响应完整编码帧拆包后送往 EP4 IN。
  * @param   data: 完整帧首地址，含 AA55 帧头 / LEN / 头字段 / 载荷 / CRC
  * @param   len: 整帧长度，单位字节，范围 8..72
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    整帧原子入队，超过 64B 拆两个报告且只有末包补零；PC 须按 LEN 重组字节流。
  */
int  bridge_usb_fr2012a_write(const uint8_t *data, uint16_t len);
/* 无参数；true 含总线不可用、EP4 排队和 FIFO 在飞，不检查 EP1/2/3。 */
/**
  * @fn      bridge_usb_fr2012a_tx_busy
  * @brief   查询 EP4 桥响应通道是否仍有数据未交给主机。
  * @param   None
  * @retval  true 表示总线不可用、EP4 排队或 FIFO 在飞
  * @note    只反映 EP4，不检查 EP1/2/3。
  */
bool bridge_usb_fr2012a_tx_busy(void);
/* 无参数/返回；保持中断可运行，最多等 100ms，退出不代表交付成功。 */
/**
  * @fn      bridge_usb_fr2012a_tx_flush
  * @brief   忙等推进 EP4 队列，最多等待 100ms。
  * @param   None
  * @retval  None
  * @note    调用期间必须保持 USB 中断可运行；退出不代表交付成功，也不丢弃未发数据。
  */
void bridge_usb_fr2012a_tx_flush(void);

/* 无线VIA/raw载荷 -> EP3 IN，与PC bridge响应分离。
 * 主循环调用，payload 非空，len=1..32B，补零至本设备64B报告。
 * 返回 PARAM/STATE/BUSY 或 OK（只表示复制到异步队列）。 */
/* ---------------------------- EP3 IN 透传 ---------------------------- */
/**
  * @fn      bridge_usb_fr2012a_tunnel_send
  * @brief   把无线侧 VIA/raw 载荷补零成本设备 64B 报告，从 EP3 IN 返回主机。
  * @param   payload: 无线载荷首地址，非空
  * @param   len: 载荷长度，单位字节，范围 1..32
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    与 PC 请求的桥响应通道分离；BRIDGE_OK 只表示已复制到异步队列。
  */
int  bridge_usb_fr2012a_tunnel_send(const uint8_t *payload, uint8_t len);

/* 主循环改 16 位非零 VID/PID；NV 由 core 负责，返回 PARAM 或 OK。
 * 断开 D+ 100ms 再连接；OK 仅表示已请求重枚举，不等待主机完成。 */
/* ---------------------------- USB 标识替换 ---------------------------- */
/**
  * @fn      bridge_usb_fr2012a_set_ids
  * @brief   替换 16 位 VID/PID 并请求主机重新枚举。
  * @param   vid: 厂商 ID，须非零
  * @param   pid: 产品 ID，须非零
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    断开 D+ 约 100ms 再连接；NV 持久化由 core 负责，BRIDGE_OK 不表示枚举完成。
  */
int  bridge_usb_fr2012a_set_ids(uint16_t vid, uint16_t pid);
/* name 为非空单字节名称，len>0，单位 B，超 BRIDGE_NAME_MAX 截断；返回 PARAM/OK。
 * 按字节扩为 UTF-16LE、不解码 UTF-8；不写 NV，同样请求重枚举。 */
/**
  * @fn      bridge_usb_fr2012a_set_name
  * @brief   替换产品名字符串描述符并请求主机重新枚举。
  * @param   name: 非空单字节名称首地址
  * @param   len: 名称长度，单位字节，大于 BRIDGE_NAME_MAX 时截断
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    按字节扩为 UTF-16LE，不解码 UTF-8；不写 NV。
  */
int  bridge_usb_fr2012a_set_name(const uint8_t *name, uint8_t len);
/* 厂商名：语义同 set_name，替换 Manufacturer String 描述符并请求重枚举。 */
/**
  * @fn      bridge_usb_fr2012a_set_manufacturer
  * @brief   替换厂商名字符串描述符并请求主机重新枚举。
  * @param   name: 非空单字节名称首地址
  * @param   len: 名称长度，单位字节，超长截断
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    语义与 set_name 相同，仅目标描述符不同。
  */
int  bridge_usb_fr2012a_set_manufacturer(const uint8_t *name, uint8_t len);

/* ---- V2 兼容接口（旧调用点沿用）---- */
/* rid 由新栈按 len 推导，本入口只做签名兼容。 */
/**
  * @fn      bridge_usb_fr2012a_send_report
  * @brief   V2 兼容入口：按报表 ID 转发一份 HID 报表，仅做签名兼容。
  * @param   rid: 报表 ID，新栈内部按 len 推导，此参数不参与分派
  * @param   payload: 有效载荷首地址
  * @param   len: 有效载荷长度，单位字节
  * @retval  同 bridge_usb_fr2012a_send
  */
int  bridge_usb_fr2012a_send_report(uint8_t rid, const uint8_t *payload, uint8_t len);
/* 无线 raw/VIA 回送主机：等价 EP3 IN 透传。 */
/**
  * @fn      bridge_usb_fr2012a_raw_in
  * @brief   无线 raw/VIA 回送主机，等价于 EP3 IN 透传。
  * @param   payload: raw 帧首地址
  * @param   len: 帧长度，单位字节，范围 1..64
  * @retval  同 bridge_usb_fr2012a_tunnel_send
  */
int  bridge_usb_fr2012a_raw_in(const uint8_t *payload, uint8_t len);
/* 无线断链：主机侧全键释放。 */
/**
  * @fn      bridge_usb_fr2012a_link_disconnected
  * @brief   无线断链时补发全零报表，释放主机侧按住的键。
  * @param   None
  * @retval  None
  */
void bridge_usb_fr2012a_link_disconnected(void);
/* 断链/切模式/复位前的主机侧全键释放（RID1..5 各发一帧全零）。 */
/**
  * @fn      port_hid_release_all
  * @brief   断链/切模式/复位前在主机侧做全键释放，RID1..5 各发一帧全零。
  * @param   None
  * @retval  None
  */
void port_hid_release_all(void);

#endif /* BRIDGE_USB_FR2012A_H */
