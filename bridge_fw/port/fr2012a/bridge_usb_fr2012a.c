/**
  ******************************************************************************
  * @file    bridge_usb_fr2012a.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 接收器 USB HID 适配层实现，负责 HID 报表编码与端点排队、
  *          远程唤醒时序、USB 标识（VID/PID/名称）动态替换与重枚举。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  * 报表映射（厂商描述符，见 usb/usb_hid_user.h）：
  *   8B 键盘(6KRO) → RID 8，展开成 core 16B NKRO 位图（EP2）
  *   2B 多媒体     → RID 2 + 2B（EP2）
  *   1B 系统控制   → RID 1 + 1B（EP2）
  *   4B 鼠标       → EP1，无 RID
  */
#include <string.h>

#include "plf.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_gpio.h"

#include "usb_core.h"
#include "usb_dev.h"
#include "usb_hid_user.h"

#include "bridge_config.h"
#include "bridge_cfg.h"
#include "bridge_types.h"
#include "bridge_log.h"
#include "bridge_port.h"

#include "bridge_usb_fr2012a.h"
#include "bridge_ble_fr2012a.h"
#include "bridge_fr2012a_sdk.h"

#define BRIDGE_MOD_USB "usb"

/* 厂商默认设备描述符（usb_hid_user.c）；本层复制成可写缓冲后再注册回去 */
extern const uint8_t USB_HID_DeviceDesc[];

#define FR_USB_DEV_DESC_LEN   18u
#define FR_USB_NAME_MAX       BRIDGE_NAME_MAX   /* 21 字节 → 44B 字符串描述符 */

/* 设备描述符偏移：idVendor@8、idProduct@10（USB 2.0 定义） */
#define FR_USB_OFF_VID        8u
#define FR_USB_OFF_PID        10u

/* 描述符指针由 USB 栈持有，副本必须常驻；名称逐字节扩成 UTF-16LE，非 UTF-8 解码。
 * suspended 由 USB 回调更新，last_suspend 是已成功回传无线侧的状态。 */
static uint8_t s_dev_desc[FR_USB_DEV_DESC_LEN];
static uint8_t s_product_desc[2u + (2u * FR_USB_NAME_MAX)];
static uint8_t s_manufacture_desc[2u + (2u * FR_USB_NAME_MAX)];
static volatile bool s_usb_suspended;
static bool s_last_suspend;
extern uint16_t USB_Device_Status;
static uint32_t s_resume_started_ms;
static uint32_t s_resume_last_ms;
static bool s_resume_active;
static bool s_wake_blocked_logged;
static volatile bool s_hid_flush_pending;

#define FR_USB_RAW_SIZE 64u
#define FR_USB_RAW_QUEUE 4u

/* 主循环独占的 4 槽环形队列：每槽固定 64B，head 为待提交槽，count 为排队槽数。
 * response 只走 EP4，tunnel 只走 EP3，互不占用对方容量。 */
typedef struct {
    uint8_t data[FR_USB_RAW_QUEUE][FR_USB_RAW_SIZE];
    uint8_t head;
    uint8_t count;
} fr_usb_queue_t;

static fr_usb_queue_t s_response_queue;
static fr_usb_queue_t s_tunnel_queue;

/* 8 槽各含 17B 报表及端点/长度（共 152B 槽存储），由主循环串行访问。
 * 鼠标与键盘等混合 HID 严格按到达顺序提交；队首端点忙会阻挡后续报表，
 * 不合并按下/释放报告。head/count 不包含已复制到端点 FIFO 的在飞报告。 */
#define FR_USB_HID_QUEUE 8u
static struct {
    uint8_t data[17];
    uint8_t endpoint;
    uint8_t len;
} s_hid_queue[FR_USB_HID_QUEUE];
static uint8_t s_hid_head;
static uint8_t s_hid_count;
/* 主循环保留最新 LED 字节；无线发送失败时不丢更新，成功后清 pending。 */
static bool s_led_pending;
static uint8_t s_led_pending_value;

/* 主循环尽量提交 HID 队首；无参数/返回值。未配置、挂起或队首忙则保留队列。 */
/* ------------------------------ 远程唤醒 ------------------------------ */
/**
  * @fn      usb_remote_wakeup_poll
  * @brief   主循环轮询总线挂起状态，需要时发出 10ms 远程唤醒信号。
  * @param   None
  * @retval  None
  * @note    仅在总线挂起且 HID 队列有待发报表时才申请唤醒，唤醒间隔限 200ms。
  */
static void usb_remote_wakeup_poll(void)
{
    uint32_t now;

    if (!s_usb_suspended) {
        if (s_resume_active) {
            usb_ResumeSignalStop();
            s_resume_active = false;
        }
        return;
    }
    now = sdk_millis();
    if (s_resume_active) {
        if ((uint32_t)(now - s_resume_started_ms) >= 10u) {
            usb_ResumeSignalStop();
            LOG_I(BRIDGE_MOD_USB, "resume signal stop pwr=%02X", (unsigned)USB->Power);
            s_resume_active = false;
            s_resume_last_ms = now;
        }
        return;
    }
    if (s_hid_count != 0u && (USB_Device_Status & DEVICE_STATUS_D1_REMOTE_WAKEUP) == 0u) {
        if (!s_wake_blocked_logged) {
            LOG_W(BRIDGE_MOD_USB, "remote wake not armed st=%04X hid=%u",
                  (unsigned)USB_Device_Status, (unsigned)s_hid_count);
            s_wake_blocked_logged = true;
        }
    }
    /* 有按键报告且主机允许远程唤醒时，先发 10ms resume 信号再等主机恢复总线。 */
    if (s_hid_count != 0u &&
        (USB_Device_Status & DEVICE_STATUS_D1_REMOTE_WAKEUP) != 0u &&
        (s_resume_last_ms == 0u || (uint32_t)(now - s_resume_last_ms) >= 200u)) {
        usb_ResumeSignalStart();
        LOG_I(BRIDGE_MOD_USB, "resume signal start st=%04X hid=%u pwr=%02X",
              (unsigned)USB_Device_Status, (unsigned)s_hid_count, (unsigned)USB->Power);
        s_resume_started_ms = now;
        s_resume_active = true;
    }
}

/* ---------------------------- HID 报表队列 ---------------------------- */
/**
  * @fn      usb_hid_drain
  * @brief   按到达顺序把 HID 队首报表提交到对应端点，成功后出队。
  * @param   None
  * @retval  None
  * @note    总线挂起或尚未枚举时不提交，队列内容保持不变。
  */
static void usb_hid_drain(void)
{
    if (s_usb_suspended || usbdev_get_device_configuration_num() == 0u) {
        return;
    }
    while (s_hid_count != 0u &&
           usb_hid_try_send(s_hid_queue[s_hid_head].endpoint,
                            s_hid_queue[s_hid_head].data,
                            s_hid_queue[s_hid_head].len)) {
        s_hid_head = (uint8_t)((s_hid_head + 1u) % FR_USB_HID_QUEUE);
        s_hid_count--;
    }
}

/* 主循环复制一个 HID 报告；endpoint 为 EP1/EP2，data 至少 len 字节，
 * len 由内部调用保证不超过 17B。返回 OK 表示已复制/提交，满队列返回 BUSY。 */
/**
  * @fn      usb_hid_enqueue
  * @brief   把一个 HID 报表复制进 8 槽环形队列，并立即尝试提交队首。
  * @param   endpoint: 目标端点（EP1 鼠标 / EP2 键盘类报表）
  * @param   data: 报表数据首地址，至少 len 字节
  * @param   len: 报表长度，单位字节，内部保证不超过 17
  * @retval  BRIDGE_OK 表示已复制入队；BRIDGE_ERR_BUSY 表示队列已满
  */
static int usb_hid_enqueue(uint8_t endpoint, const uint8_t *data, uint8_t len)
{
    uint8_t tail;

    usb_hid_drain();
    if (s_hid_count == FR_USB_HID_QUEUE) {
        return BRIDGE_ERR_BUSY;
    }
    tail = (uint8_t)((s_hid_head + s_hid_count) % FR_USB_HID_QUEUE);
    memcpy(s_hid_queue[tail].data, data, len);
    s_hid_queue[tail].len = len;
    s_hid_queue[tail].endpoint = endpoint;
    s_hid_count++;
    usb_hid_drain();
    return BRIDGE_OK;
}

/* VIA：ISR 单生产者、主循环单消费者，4 槽各 32B；单调 uint8 索引相减计数，
 * __DMB 保证先复制槽再发布索引。满队列丢新报表，不覆盖尚未发送的数据。 */
/* -------------------------- VIA（EP3 OUT）通道 -------------------------- */
static uint8_t s_via_rx[FR_USB_RAW_QUEUE][32];
static volatile uint8_t s_via_write;
static volatile uint8_t s_via_read;

/* EP3 OUT ISR 入口：data 为当前 USB 包，len 单位 B（1..64），返回无。
 * V2（仅接收器）没有 PC → 桥的 AA55 命令通道，EP3 OUT 只承载 VIA 32B 报表；
 * 允许主机按 64B 报表补零发送。满队列丢新包，无线转发留给主循环。 */
/**
  * @fn      bridge_usb_fr2012a_receive
  * @brief   EP3 OUT 中断入口，把主机下发的 32B VIA 报表复制进接收环。
  * @param   data: 当前 USB 包数据首地址
  * @param   len: 包长度，单位字节，仅接受 32 或 64（后 32 字节须全为零）
  * @retval  None
  * @note    ISR 内只入队，无线转发由主循环 usb_via_poll 完成。
  */
void bridge_usb_fr2012a_receive(const uint8_t *data, uint16_t len)
{
    if (data == NULL || len == 0u || len > FR_USB_RAW_SIZE) {
        return;
    }
    if (len != 32u && len != FR_USB_RAW_SIZE) {
        return;
    }
    for (uint16_t i = 32u; i < len; i++) {
        if (data[i] != 0u) {
            return;
        }
    }
    if ((uint8_t)(s_via_write - s_via_read) == FR_USB_RAW_QUEUE) {
        return;
    }
    memcpy(s_via_rx[s_via_write % FR_USB_RAW_QUEUE], data, 32u);
    __DMB();
    s_via_write++;
}

/* 主循环每次尝试无线转发一份 32B VIA；无参数/返回值。
 * BUSY/GAP 保留队首重试，其余结果（包括未连接）消费该槽；ISR 绝不发无线。 */
/**
  * @fn      usb_via_poll
  * @brief   主循环把 VIA 接收环中的一份 32B 报表转发到无线链路。
  * @param   None
  * @retval  None
  * @note    只有暂忙（BUSY/GAP）保留队首重试，其余结果均消费该槽。
  */
static void usb_via_poll(void)
{
    int rc;

    if (s_via_read == s_via_write) {
        return;
    }
    __DMB();
    rc = port_tunnel_send(BRIDGE_TUNNEL_USB,
                          s_via_rx[s_via_read % FR_USB_RAW_QUEUE], 32u);
    if (rc != BRIDGE_ERR_BUSY && rc != BRIDGE_ERR_GAP) {
        /* 未连接等终态不无限重试；只有暂忙才保留，发送只在主循环。 */
        __DMB();
        s_via_read++;
    }
}

/* 无参数；返回总线未挂起且已配置，不代表某端点 FIFO 空闲。 */
/* ---------------------- 桥响应 / 透传发送队列 ---------------------- */
/**
  * @fn      usb_ready
  * @brief   判断 USB 总线当前是否可用于发送报表。
  * @param   None
  * @retval  true 表示总线未挂起且已完成配置；不代表某端点 FIFO 空闲
  */
static bool usb_ready(void)
{
    return !s_usb_suspended && usbdev_get_device_configuration_num() != 0u;
}

/* 主循环向 endpoint（EP3/EP4）最多提交 queue 的一个槽；返回无。
 * EP3 是 32B VIA 报表，其余（EP4 桥帧）按 64B 缓冲发送。
 * 仅 FIFO 接受后出队，未就绪或端点忙不改动队列。 */
/**
  * @fn      usb_queue_drain
  * @brief   向指定端点提交 4 槽环形队列中的一槽数据。
  * @param   queue: 待发送队列指针
  * @param   endpoint: 目标端点，EP3 发 32B，EP4 发 64B
  * @retval  None
  * @note    仅端点 FIFO 接收后出队，未就绪或端点忙时队列不变。
  */
static void usb_queue_drain(fr_usb_queue_t *queue, uint8_t endpoint)
{
    uint8_t len = (endpoint == ENDPOINT_3) ? 32u : FR_USB_RAW_SIZE;

    if (usb_ready() && queue->count != 0u &&
        usb_hid_try_send(endpoint, queue->data[queue->head], len)) {
        queue->head = (uint8_t)((queue->head + 1u) % FR_USB_RAW_QUEUE);
        queue->count--;
    }
}

/* 主循环将 data 的 len 字节复制到 queue 并补零到 64B，endpoint 指定发送端点。
 * 内部调用保证 len<=64；返回 OK=接受、STATE=总线不可用、BUSY=4 槽已满。 */
/**
  * @fn      usb_queue_push
  * @brief   把 len 字节数据补零到 64B 后压入环形队列并尝试提交。
  * @param   queue: 目标队列指针
  * @param   endpoint: 发送端点（EP3 / EP4）
  * @param   data: 待发送数据首地址
  * @param   len: 有效数据长度，单位字节，内部保证不超过 64
  * @retval  BRIDGE_OK 表示已接受；BRIDGE_ERR_STATE 总线不可用；BRIDGE_ERR_BUSY 队列已满
  */
static int usb_queue_push(fr_usb_queue_t *queue, uint8_t endpoint,
                          const uint8_t *data, uint8_t len)
{
    uint8_t tail;

    if (!usb_ready()) {
        return BRIDGE_ERR_STATE;
    }
    usb_queue_drain(queue, endpoint);
    if (queue->count == FR_USB_RAW_QUEUE) {
        return BRIDGE_ERR_BUSY;
    }
    tail = (uint8_t)((queue->head + queue->count) % FR_USB_RAW_QUEUE);
    memset(queue->data[tail], 0, FR_USB_RAW_SIZE);
    memcpy(queue->data[tail], data, len);
    queue->count++;
    usb_queue_drain(queue, endpoint);
    return BRIDGE_OK;
}

/* 主循环提交完整 bridge 编码帧到 EP4；data 含帧头/CRC，len 为总字节数 8..72。
 * 校验帧头与 LEN 一致性但不重算 CRC；返回 PARAM/STATE/BUSY 或 OK。
 * OK 只承诺整帧复制到持久队列，并非主机已收；调用后可复用 data。 */
/**
  * @fn      bridge_usb_fr2012a_write
  * @brief   把一个完整的桥编码帧拆分后排入 EP4 发送队列。
  * @param   data: 帧首地址，含 AA55 帧头、LEN 字段、载荷与 CRC
  * @param   len: 整帧长度，单位字节，范围 8..72
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    整帧原子入队，中间包不补零，只有末包补零；不重算 CRC。
  */
int bridge_usb_fr2012a_write(const uint8_t *data, uint16_t len)
{
    uint8_t slots;

    if (data == NULL || len < 8u || len > BRIDGE_MAX_PAYLOAD + 8u ||
        data[0] != 0xAAu || data[1] != 0x55u ||
        (uint16_t)data[2] + 8u != len) {
        return BRIDGE_ERR_PARAM;
    }
    if (!usb_ready()) {
        return BRIDGE_ERR_STATE;
    }
    usb_queue_drain(&s_response_queue, ENDPOINT_4);
    slots = (uint8_t)((len + FR_USB_RAW_SIZE - 1u) / FR_USB_RAW_SIZE);
    if ((uint8_t)(FR_USB_RAW_QUEUE - s_response_queue.count) < slots) {
        return BRIDGE_ERR_BUSY;
    }
    /* 整帧原子入队：中间包无填充，末包补零。PC按LEN拼连续字节流，
     * 不能把每个64B报告都当成新帧；完成CRC后忽略末包填充。 */
    for (uint16_t offset = 0u; offset < len; offset += FR_USB_RAW_SIZE) {
        uint8_t tail = (uint8_t)((s_response_queue.head +
                                 s_response_queue.count) % FR_USB_RAW_QUEUE);
        uint16_t remaining = (uint16_t)(len - offset);
        uint8_t chunk = (uint8_t)((remaining > FR_USB_RAW_SIZE) ?
                                 FR_USB_RAW_SIZE : remaining);
        memset(s_response_queue.data[tail], 0, FR_USB_RAW_SIZE);
        memcpy(s_response_queue.data[tail], &data[offset], chunk);
        s_response_queue.count++;
    }
    usb_queue_drain(&s_response_queue, ENDPOINT_4);
    return BRIDGE_OK;
}

/* 主循环查询并顺便推进 EP4；无参数，未就绪/有排队/有在飞报告均返回 true。 */
/**
  * @fn      bridge_usb_fr2012a_tx_busy
  * @brief   查询 EP4 桥响应通道是否仍有数据未交给主机。
  * @param   None
  * @retval  true 表示总线不可用、队列有排队或端点 FIFO 仍在飞
  */
bool bridge_usb_fr2012a_tx_busy(void)
{
    if (!usb_ready()) {
        return true;
    }
    usb_queue_drain(&s_response_queue, ENDPOINT_4);
    return s_response_queue.count != 0u || usb_hid_tx_busy(ENDPOINT_4);
}

/* 无参数/返回值；主循环最多忙等 100ms 推进 EP4，需保持 USB 中断可运行。
 * 超时或总线不可用即退出，不清队列，也不保证主机已经接收。 */
/**
  * @fn      bridge_usb_fr2012a_tx_flush
  * @brief   主循环忙等推进 EP4 队列，最多等待 100ms。
  * @param   None
  * @retval  None
  * @note    调度期间必须保持 USB 中断可运行；退出不代表主机已接收，也不清队列。
  */
void bridge_usb_fr2012a_tx_flush(void)
{
    uint32_t start = sdk_millis();

    while (usb_ready() && bridge_usb_fr2012a_tx_busy() &&
           (uint32_t)(sdk_millis() - start) < 100u) {
        usb_queue_drain(&s_response_queue, ENDPOINT_4);
    }
}

/* 主循环把无线 VIA/raw payload（len=1..32B）复制并补零为 EP3 IN 的 64B 报告。
 * 返回 PARAM/STATE/BUSY 或 OK；OK 仅表示队列接受，不是 USB 交付确认。 */
/**
  * @fn      bridge_usb_fr2012a_tunnel_send
  * @brief   把无线侧的 raw/VIA 载荷补零成 EP3 IN 的 64B 报告。
  * @param   payload: 无线载荷首地址
  * @param   len: 载荷长度，单位字节，范围 1..32
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    BRIDGE_OK 只表示已复制进异步队列，不是 USB 交付确认。
  */
int bridge_usb_fr2012a_tunnel_send(const uint8_t *payload, uint8_t len)
{
    if (payload == NULL || len == 0u || len > 32u) {
        return BRIDGE_ERR_PARAM;
    }
    return usb_queue_push(&s_tunnel_queue, ENDPOINT_3, payload, len);
}

/* name 为至少 len 字节的单字节名称，len 单位 B，截断至 FR_USB_NAME_MAX；返回无。
 * 生成 UTF-16LE 字符串描述符（高字节置零），bLength=2+2*len，写入 desc 并注册。 */
/* ------------------------- 描述符与 USB 标识 ------------------------- */
/**
  * @fn      usb_build_string_desc
  * @brief   把单字节名称逐字节扩成 UTF-16LE 字符串描述符。
  * @param   desc: 输出描述符缓冲区，至少 2+2*len 字节
  * @param   name: 单字节名称首地址
  * @param   len: 名称长度，单位字节，超长截断到 FR_USB_NAME_MAX
  * @retval  None
  */
static void usb_build_string_desc(uint8_t *desc, const uint8_t *name, uint8_t len)
{
    if (len > FR_USB_NAME_MAX) {
        len = FR_USB_NAME_MAX;
    }
    desc[0] = (uint8_t)(2u + (len * 2u));
    desc[1] = 0x03;
    for (uint8_t i = 0u; i < len; i++) {
        desc[2u + (i * 2u)] = name[i];
        desc[3u + (i * 2u)] = 0x00;
    }
}

/* 产品名描述符常驻缓冲并注册到 USB 栈；不落 NV，返回无。 */
/**
  * @fn      usb_set_product_name
  * @brief   生成产品名字符串描述符并注册到 USB 栈。
  * @param   name: 单字节产品名首地址
  * @param   len: 名称长度，单位字节
  * @retval  None
  * @note    描述符缓冲区常驻，不写入 NV 存储。
  */
static void usb_set_product_name(const uint8_t *name, uint8_t len)
{
    usb_build_string_desc(s_product_desc, name, len);
    usbdev_get_string_Product(s_product_desc);
}

/* 厂商名描述符常驻缓冲并注册到 USB 栈；不落 NV，返回无。 */
/**
  * @fn      usb_set_manufacture_name
  * @brief   生成厂商名字符串描述符并注册到 USB 栈。
  * @param   name: 单字节厂商名首地址
  * @param   len: 名称长度，单位字节
  * @retval  None
  * @note    描述符缓冲区常驻，不写入 NV 存储。
  */
static void usb_set_manufacture_name(const uint8_t *name, uint8_t len)
{
    usb_build_string_desc(s_manufacture_desc, name, len);
    usbdev_get_string_Manufacture(s_manufacture_desc);
}

/* 将 16 位 VID/PID 按 USB 小端布局写常驻设备描述符并注册；不落 NV，返回无。 */
/**
  * @fn      usb_apply_ids
  * @brief   按 USB 小端布局把 16 位 VID/PID 写入设备描述符副本并注册。
  * @param   vid: 厂商 ID（idVendor 字段，偏移 8）
  * @param   pid: 产品 ID（idProduct 字段，偏移 10）
  * @retval  None
  * @note    只改内存副本，不写入 NV 存储。
  */
static void usb_apply_ids(uint16_t vid, uint16_t pid)
{
    s_dev_desc[FR_USB_OFF_VID]     = (uint8_t)(vid & 0xFFu);
    s_dev_desc[FR_USB_OFF_VID + 1] = (uint8_t)((vid >> 8) & 0xFFu);
    s_dev_desc[FR_USB_OFF_PID]     = (uint8_t)(pid & 0xFFu);
    s_dev_desc[FR_USB_OFF_PID + 1] = (uint8_t)((pid >> 8) & 0xFFu);
    usbdev_get_dev_desc(s_dev_desc);
}

/* 主循环强制断开总线 200ms 再连接，请求主机重读描述符；无参数/返回值。
 * GPIO 复用模式的 USB 仅切 PS0 往往不会让主机看到断开，必须把 PA4/PA5
 * 切回 GPIO 输出低电平形成真实 SE0 再恢复 USB 复用与 D+ 上拉。
 * 清配置/挂起标志以阻止未枚举发送，不清本层软件队列；此函数本身不保证枚举成功。
 * 后续总线复位由 usb_reset_handler 重新注册当前 VID/PID、产品名与厂商名描述符。 */
/**
  * @fn      usb_reenumerate
  * @brief   强制断开总线约 200ms 后重新连接，请求主机重读描述符。
  * @param   None
  * @retval  None
  * @note    PA4/PA5 须切回 GPIO 输出低电平形成真实 SE0，单切 PS0 主机看不到断开。
  */
static void usb_reenumerate(void)
{
    extern uint8_t USB_Configuration;

    usb_DP_Pullup_Disable();
    USB_Configuration = 0u;
    s_usb_suspended = false;

    sdk_gpio_out_init('A', 4u, false);
    sdk_gpio_out_init('A', 5u, false);
    sdk_delay_ms(200u);

    pmu_usb_pad_ctrl(false);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, PORTA4_FUNC_USB_DP);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, PORTA5_FUNC_USB_DM);
    usb_DP_Pullup_Enable();
}

/* USB 挂起回调仅置共享状态；无参数/返回值，不在回调内发送无线或清队列。 */
/* ---------------------------- USB 中断回调 ---------------------------- */
/**
  * @fn      usb_suspend_handler
  * @brief   总线挂起回调，置共享挂起标志并打开 SOF 中断。
  * @param   None
  * @retval  None
  * @note    回调内不做无线操作，避免长时间占用中断。
  */
static void usb_suspend_handler(void)
{
    s_usb_suspended = true;
    s_wake_blocked_logged = false;
    /* 挂起后才打开 SOF 中断：远程唤醒后主机恢复总线会重新发 SOF，
     * 用它判定总线已恢复；常开会造成 SOF 中断风暴拖死主循环。 */
    (void)USB->IntrUSB;
    USB->IntrUSBE |= USB_INT_STATUS_SOF;
    LOG_I(BRIDGE_MOD_USB, "usb suspend st=%04X", (unsigned)USB_Device_Status);
}

/* USB 恢复回调只清挂起标志；无参数/返回值，无线通知由 poll 重试。 */
/**
  * @fn      usb_resume_handler
  * @brief   总线恢复回调，关闭 SOF 中断并清除挂起标志。
  * @param   None
  * @retval  None
  * @note    无线侧的主机电源通知由主循环 poll 重试，不在此发送。
  */
static void usb_resume_handler(void)
{
    USB->IntrUSBE &= (uint8_t)~USB_INT_STATUS_SOF;
    s_usb_suspended = false;
    LOG_I(BRIDGE_MOD_USB, "irq resume st=%04X hid=%u", (unsigned)USB_Device_Status,
          (unsigned)s_hid_count);
}

/* 远程唤醒后主机恢复总线会重新发 SOF；以此判定总线已恢复，避免仅等 RESUME 中断。
 * 仅首次 SOF 清挂起并关掉 SOF 中断，不在此提交 HID（提交留给主循环 poll）。 */
/**
  * @fn      usb_sof_handler
  * @brief   SOF 中断回调，用首个 SOF 判定远程唤醒后总线已恢复。
  * @param   None
  * @retval  None
  * @note    只在挂起态处理一次，处理完立即关闭 SOF 中断以避开中断风暴。
  */
static void usb_sof_handler(void)
{
    USB->IntrUSBE &= (uint8_t)~USB_INT_STATUS_SOF;
    if (s_usb_suspended) {
        s_usb_suspended = false;
        LOG_I(BRIDGE_MOD_USB, "sof wake st=%04X hid=%u", (unsigned)USB_Device_Status,
              (unsigned)s_hid_count);
    }
}

/**
  * @fn      usb_reset_handler
  * @brief   总线复位回调，重新注册描述符与中断回调并清除唤醒/挂起状态。
  * @param   None
  * @retval  None
  * @note    复位只置 s_hid_flush_pending，HID 队列由主循环丢弃以避免 ISR 并发。
  */
static void usb_reset_handler(void)
{
    usb_hid_init();
    usbdev_get_dev_desc(s_dev_desc);
    usbdev_get_string_Product(s_product_desc);
    usbdev_get_string_Manufacture(s_manufacture_desc);
    USB_Reset_Handler = usb_reset_handler;
    USB_Suspend_Handler = usb_suspend_handler;
    USB_Resume_Handler = usb_resume_handler;
    USB_SOF_Handler = usb_sof_handler;
    USB->IntrUSBE &= (uint8_t)~USB_INT_STATUS_SOF;
    usb_ResumeSignalStop();
    s_resume_active = false;
    s_usb_suspended = false;
    /* 总线复位意味着主机重新枚举；队列由主循环丢弃，避免 ISR 并发改计数。 */
    s_hid_flush_pending = true;
    s_wake_blocked_logged = false;
    LOG_I(BRIDGE_MOD_USB, "bus reset st=%04X", (unsigned)USB_Device_Status);
}

/* 启动时初始化软件队列、专用 USB PHY、IRQ 优先级 1 与回调，
 * 从 bridge_cfg 应用 VID/PID/名称后打开 D+；无参数/返回值，不等待枚举完成。 */
/* ------------------------------ 初始化 ------------------------------ */
/**
  * @fn      bridge_usb_fr2012a_init
  * @brief   初始化 USB 软件队列、专用 PHY、IRQ 优先级与回调，并套用 NV 中的 USB 标识。
  * @param   None
  * @retval  None
  * @note    末尾打开 D+ 上拉，不等待枚举完成；标识来自 bridge_cfg。
  */
void bridge_usb_fr2012a_init(void)
{
    const bridge_cfg_t *cfg;

    memset(&s_response_queue, 0, sizeof(s_response_queue));
    memset(&s_tunnel_queue, 0, sizeof(s_tunnel_queue));
    s_usb_suspended = false;
    s_last_suspend = false;
    s_resume_active = false;
    s_resume_started_ms = 0u;
    s_resume_last_ms = 0u;
    s_via_write = 0u;
    s_via_read = 0u;
    s_hid_head = 0u;
    s_hid_count = 0u;
    s_led_pending = false;

    __SYSTEM_USB_CLK_ENABLE();
    __SYSTEM_GPIO_CLK_ENABLE();

    /* FR2012A-U 无专用 USB 引脚，PA4/PA5 复用为 USB_DP/DM。
     * 按《FR201x 系列 FAQ》第 9 页的 GPIO 复用配置：
     * 1) PMU USB pad 设为 false；
     * 2) 端口复用切到 USB_DP/USB_DM；
     * 3) usb_device_init 后把 OTG_CTRL 改成 0x000C5F09（GPIO 代替 USB PHY）。 */
    NVIC_DisableIRQ(USBMCU_IRQn);
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_SetPriority(USBMCU_IRQn, 1u);

    pmu_usb_pad_ctrl(false);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, PORTA4_FUNC_USB_DP);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, PORTA5_FUNC_USB_DM);

    usb_device_init();
    *(volatile uint32_t *)0x5000003Cu = 0x000C5F09u;
    usb_DP_Pullup_Disable();
    usb_hid_init();             /* 先按厂商默认描述符完成注册 */

    /* 新 SDK 通过回调通知总线挂起/恢复；SOF 用于识别远程唤醒后的总线恢复 */
    USB_Reset_Handler   = usb_reset_handler;
    USB_Suspend_Handler = usb_suspend_handler;
    USB_Resume_Handler  = usb_resume_handler;
    USB_SOF_Handler     = usb_sof_handler;

    /* 换成可写副本，再套用 NV 中的标识（VID/PID、产品名、厂商名由命令写入） */
    memcpy(s_dev_desc, USB_HID_DeviceDesc, sizeof(s_dev_desc));
    cfg = bridge_cfg_get();
    usb_apply_ids(cfg->usb_vid, cfg->usb_pid);
    usb_set_product_name((const uint8_t *)bridge_cfg_usb_name(),
                         bridge_cfg_usb_name_len());
    usb_set_manufacture_name((const uint8_t *)bridge_cfg_usb_manufacturer(),
                             bridge_cfg_usb_manufacturer_len());

    /* 清掉初始化阶段可能残留的 USB 状态，再开中断与 D+ 上拉。 */
    (void)USB->IntrUSB;
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_EnableIRQ(USBMCU_IRQn);
    usb_DP_Pullup_Enable();

    LOG_I(BRIDGE_MOD_USB, "usb hid up vid=%04X pid=%04X",
          (unsigned)cfg->usb_vid, (unsigned)cfg->usb_pid);
}

/* 主循环应用非零 16 位 VID/PID 并请求重枚举；返回 PARAM 或 OK。
 * 不负责 NV 持久化；OK 不表示主机重新枚举已经完成。 */
/**
  * @fn      bridge_usb_fr2012a_set_ids
  * @brief   应用新的 16 位 VID/PID 并请求主机重新枚举。
  * @param   vid: 厂商 ID，0 视为非法
  * @param   pid: 产品 ID，0 视为非法
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    不负责 NV 持久化；BRIDGE_OK 不表示主机已完成重枚举。
  */
int bridge_usb_fr2012a_set_ids(uint16_t vid, uint16_t pid)
{
    if ((vid == 0u) || (pid == 0u)) {
        return BRIDGE_ERR_PARAM;
    }
    usb_apply_ids(vid, pid);
    usb_reenumerate();
    LOG_I(BRIDGE_MOD_USB, "usb ids applied vid=%04X pid=%04X",
          (unsigned)vid, (unsigned)pid);
    return BRIDGE_OK;
}

/* 主循环复制 name 的 len 字节（非零，超长截断）并请求重枚举；返回 PARAM 或 OK。
 * 不写 NV，不解码 UTF-8，OK 不表示主机已读取名称。 */
/**
  * @fn      bridge_usb_fr2012a_set_name
  * @brief   替换产品名字符串描述符并请求主机重新枚举。
  * @param   name: 单字节产品名首地址，非空
  * @param   len: 名称长度，单位字节，超长截断
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    不写 NV、不解码 UTF-8；BRIDGE_OK 不表示主机已读取名称。
  */
int bridge_usb_fr2012a_set_name(const uint8_t *name, uint8_t len)
{
    if ((name == NULL) || (len == 0u)) {
        return BRIDGE_ERR_PARAM;
    }
    usb_set_product_name(name, len);
    usb_reenumerate();
    LOG_I(BRIDGE_MOD_USB, "usb product name applied (%uB)", (unsigned)len);
    return BRIDGE_OK;
}

/* 主循环复制 name 的 len 字节（非零，超长截断）并请求重枚举；返回 PARAM 或 OK。
 * 不写 NV，不解码 UTF-8，OK 不表示主机已读取名称。 */
/**
  * @fn      bridge_usb_fr2012a_set_manufacturer
  * @brief   替换厂商名字符串描述符并请求主机重新枚举。
  * @param   name: 单字节厂商名首地址，非空
  * @param   len: 名称长度，单位字节，超长截断
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_PARAM
  * @note    不写 NV、不解码 UTF-8；BRIDGE_OK 不表示主机已读取名称。
  */
int bridge_usb_fr2012a_set_manufacturer(const uint8_t *name, uint8_t len)
{
    if ((name == NULL) || (len == 0u)) {
        return BRIDGE_ERR_PARAM;
    }
    usb_set_manufacture_name(name, len);
    usb_reenumerate();
    LOG_I(BRIDGE_MOD_USB, "usb manufacturer applied (%uB)", (unsigned)len);
    return BRIDGE_OK;
}

/* in 为 8B 6KRO（mod、保留、6 个 usage），out 至少 17B；返回无。
 * 输出 [0]=RID8，[1]=修饰键，[2..16]=usage 4..123 的 120 位位图；
 * 忽略保留字节与范围外 usage，不扩展为大于 core 定义的位图。 */
/* ---------------------------- HID 报表编码 ---------------------------- */
/**
  * @fn      usb_pack_nkro
  * @brief   把 8B 6KRO 键盘报表展开成 17B RID8 NKRO 位图报表。
  * @param   in: 6KRO 报表首地址，[0] 修饰键，[2..7] 为 6 个 usage
  * @param   out: 输出缓冲区，至少 17 字节
  * @retval  None
  * @note    只映射 usage 4..123，忽略保留字节与范围外 usage。
  */
static void usb_pack_nkro(const uint8_t *in, uint8_t out[17])
{
    memset(out, 0, 17u);
    out[0] = (uint8_t)KB_RID;
    out[1] = in[0];                     /* 修饰键 0xE0..0xE7 → bit0..7 */

    for (uint8_t i = 2u; i < BRIDGE_REPORT_KEYBOARD_LEN; i++) {
        uint8_t kc = in[i];

        if ((kc >= BRIDGE_NKRO_USAGE_BASE) && (kc <= 0x7Bu)) {
            uint8_t bit = (uint8_t)(kc - BRIDGE_NKRO_USAGE_BASE);

            out[2u + (bit / 8u)] |= (uint8_t)(1u << (bit % 8u));
        }
    }
}

/* 31B NKEY 报表 = 1B 修饰键 + 30B 位图（usage 0..239，bit n=usage n）。
 * 接收器 USB RID8 只暴露 usage 4..123 的 120 位（15B），按位右移 4 位截取。 */
/**
  * @fn      usb_pack_nkro31
  * @brief   把 31B NKEY 报表截取成 17B RID8 报表（usage 右移 4 位）。
  * @param   in: NKEY 报表首地址，[0] 修饰键，[1..30] 为 usage 0..239 位图
  * @param   out: 输出缓冲区，至少 17 字节
  * @retval  None
  * @note    USB RID8 只暴露 usage 4..123 的 120 位（15B）。
  */
static void usb_pack_nkro31(const uint8_t *in, uint8_t out[17])
{
    memset(out, 0, 17u);
    out[0] = (uint8_t)KB_RID;
    out[1] = in[0];
    for (uint8_t i = 0u; i < 15u; i++) {
        out[2u + i] = (uint8_t)((in[1u + i] >> 4) | (in[2u + i] << 4));
    }
}

/* 主循环按 len（B）识别无 RID 的无线 HID：4B 鼠标→EP1；8B 6KRO、
 * 16B NKRO 或 31B NKEY→EP2 RID8；2B 消费者→RID2+usage_LE；1B 系统→RID1+位掩码。
 * payload 在返回前已复制；返回 PARAM/STATE/UNSUPPORTED/BUSY 或 OK（异步接受）。 */
/**
  * @fn      bridge_usb_fr2012a_send
  * @brief   按报表长度识别无线 HID 类型，编码后分别提交到 EP1 / EP2。
  * @param   payload: 无线侧报表首地址
  * @param   len: 报表长度，单位字节（4 鼠标 / 8 6KRO / 16 NKRO / 31 NKEY / 2 消费者 / 1 系统）
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_UNSUPPORTED / BRIDGE_ERR_BUSY
  * @note    总线挂起时仍允许入队，由 poll 先发远程唤醒再提交。
  */
int bridge_usb_fr2012a_send(const uint8_t *payload, uint8_t len)
{
    uint8_t s_report[17];
    uint8_t report_len;

    if (payload == NULL || len == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    if (s_usb_suspended) {
        LOG_I(BRIDGE_MOD_USB, "send while suspended len=%u st=%04X cfg=%u",
              (unsigned)len, (unsigned)USB_Device_Status,
              (unsigned)usbdev_get_device_configuration_num());
    }

    /* USB 处于 selective suspend 时仍允许入队：报告留在持久队列里，
     * 由 poll 中的远程唤醒逻辑先发 resume，再在恢复后提交给主机。 */
    if (usbdev_get_device_configuration_num() == 0u) {
        return BRIDGE_ERR_STATE;
    }

    switch (len) {
    case BRIDGE_REPORT_MOUSE_LEN:
        return usb_hid_enqueue(ENDPOINT_1, payload, len);

    case BRIDGE_REPORT_KEYBOARD_LEN:
        usb_pack_nkro(payload, s_report);
        report_len = 17u;
        break;

    case BRIDGE_REPORT_NKRO_LEN:
        s_report[0] = KB_RID;
        memcpy(&s_report[1], payload, BRIDGE_REPORT_NKRO_LEN);
        report_len = 17u;
        break;

    case 31u:
        usb_pack_nkro31(payload, s_report);
        report_len = 17u;
        break;

    case BRIDGE_REPORT_CONSUMER_LEN:
        s_report[0] = (uint8_t)CONSUMER_RID;
        s_report[1] = payload[0];
        s_report[2] = payload[1];
        report_len = 3u;
        break;

    case BRIDGE_REPORT_SYSTEM_LEN:
        s_report[0] = (uint8_t)ACPI_RID;
        s_report[1] = payload[0];
        report_len = 2u;
        break;

    default:
        return BRIDGE_ERR_UNSUPPORTED;
    }
    return usb_hid_enqueue(ENDPOINT_2, s_report, report_len);
}

/* 主循环周期入口，无参数/返回值：转发一份 VIA、推进 HID/EP4/EP3 队列，
 * 再把最新 LED/挂起状态发向 BLE；失败保留状态重试，不在 USB ISR 内做无线操作。 */
/* ---------------------------- 主循环周期入口 ---------------------------- */
/**
  * @fn      bridge_usb_fr2012a_poll
  * @brief   主循环周期入口：转发 VIA、推进各发送队列，并把 LED/挂起状态回传 BLE。
  * @param   None
  * @retval  None
  * @note    发送失败保留状态下次重试；所有无线操作只在此处执行。
  */
void bridge_usb_fr2012a_poll(void)
{
    static uint16_t s_dbg_status = DEVICE_STATUS_D1_REMOTE_WAKEUP;
    if (USB_Device_Status != s_dbg_status) {
        LOG_I(BRIDGE_MOD_USB, "dev st %04X->%04X", (unsigned)s_dbg_status,
              (unsigned)USB_Device_Status);
        s_dbg_status = USB_Device_Status;
    }
    if (s_hid_flush_pending) {
        s_hid_flush_pending = false;
        s_hid_head = 0u;
        s_hid_count = 0u;
    }
    usb_via_poll();
    usb_remote_wakeup_poll();
    usb_hid_drain();
    usb_queue_drain(&s_response_queue, ENDPOINT_4);
    usb_queue_drain(&s_tunnel_queue, ENDPOINT_3);

    if (usb_hid_take_led_change() != 0u) {
        s_led_pending_value = usb_hid_led_state();
        s_led_pending = true;
    }
    /* 发送失败保留最新状态，下一次poll重试，不因清change而丢失。 */
    if (s_led_pending && bridge_fr_ble_send_led(s_led_pending_value) == BRIDGE_OK) {
        s_led_pending = false;
    }

    if (s_last_suspend != s_usb_suspended &&
        bridge_fr_ble_send_host_power(s_usb_suspended ? 1u : 0u) == BRIDGE_OK) {
        s_last_suspend = s_usb_suspended;
    }
}

/* ===========================================================================
 * 兼容接口：V2 端口层（bridge_port_fr2012a.c / core bridge_hid）沿用旧函数名。
 * 新 USB 栈已按报表长度自行选端点，这里只做名称适配，不复制队列逻辑。
 * =========================================================================== */

/* rid 由新栈按 len 推导，旧调用点的 rid 参数仅保留签名兼容。 */
/**
  * @fn      bridge_usb_fr2012a_send_report
  * @brief   按报表 ID 把一份 HID 报表转发到 EP1 / EP2。
  * @param   rid: 报表 ID（0 鼠标，1 系统控制，2 消费者，8 NKRO 键盘）
  * @param   payload: 去掉报表 ID 后的有效载荷首地址
  * @param   len: 有效载荷长度，单位字节，超长按描述符截断
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_UNSUPPORTED / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    与 bridge_usb_fr2012a_send 走同一队列，仅入队成功才返回 BRIDGE_OK。
  */
int bridge_usb_fr2012a_send_report(uint8_t rid, const uint8_t *payload, uint8_t len)
{
    (void)rid;
    return bridge_usb_fr2012a_send(payload, len);
}

/* 无线 raw/VIA 回送主机：等价于 EP3 IN 透传。 */
/**
  * @fn      bridge_usb_fr2012a_raw_in
  * @brief   把无线侧的 raw 帧补零成 64B 报告，从 EP3 IN 返回 VIA 工具。
  * @param   payload: raw 帧首地址，长度须不小于帧头内的 LEN 字段
  * @param   len: 整帧长度，单位字节，范围 1..64
  * @retval  BRIDGE_OK / BRIDGE_ERR_PARAM / BRIDGE_ERR_STATE / BRIDGE_ERR_BUSY
  * @note    BRIDGE_OK 只表示已复制进异步队列，不是 USB 交付确认。
  */
int bridge_usb_fr2012a_raw_in(const uint8_t *payload, uint8_t len)
{
    return bridge_usb_fr2012a_tunnel_send(payload, len);
}

/* 无线断链：主机侧全键释放，避免悬挂按键。 */
/**
  * @fn      port_hid_release_all
  * @brief   按描述符定义的“全零”报表，向键盘/鼠标/系统/消费者四类端点各发一次。
  * @param   None
  * @retval  None
  * @note    用于通道切换等场景兜底释放按住的键；队列满时静默丢弃，不重试。
  */
void port_hid_release_all(void)
{
    static const uint8_t zeros[BRIDGE_REPORT_NKRO_LEN] = {0};

    (void)bridge_usb_fr2012a_send(zeros, BRIDGE_REPORT_MOUSE_LEN);
    (void)bridge_usb_fr2012a_send(zeros, BRIDGE_REPORT_KEYBOARD_LEN);
    (void)bridge_usb_fr2012a_send(zeros, BRIDGE_REPORT_NKRO_LEN);
    (void)bridge_usb_fr2012a_send(zeros, BRIDGE_REPORT_CONSUMER_LEN);
    (void)bridge_usb_fr2012a_send(zeros, BRIDGE_REPORT_SYSTEM_LEN);
}

/**
  * @fn      bridge_usb_fr2012a_link_disconnected
  * @brief   无线链路断开回调，把四类 HID 报表全部置零以释放主机侧按住的键。
  * @param   None
  * @retval  None
  * @note    HID 侧只是补发“全零报表”，不在这里拆链路；队列满时静默丢弃。
  */
void bridge_usb_fr2012a_link_disconnected(void)
{
    port_hid_release_all();
}
