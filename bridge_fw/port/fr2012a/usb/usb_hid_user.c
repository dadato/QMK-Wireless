#include "usb_hid_user.h"
#include "plf.h"
#include "bridge_ble_fr2012a.h"

static volatile uint8_t s_led_state;
static volatile uint8_t s_led_changed;
static uint8_t s_control_interface;

const uint8_t USB_HID_DeviceDesc[] = {
    18, 1, 0, 2, 0, 0, 0, 64, 0x81, 0x2F, 0x08, 0x21,
    0, 0x20, 1, 2, 0, 1
};

/* 接口0为 Boot 键盘，无报告ID，输入8字节。 */
static const uint8_t s_boot_desc[] = {
    0x05,0x01,0x09,0x06,0xA1,0x01,
    0x05,0x07,0x19,0xE0,0x29,0xE7,0x15,0,0x25,1,
    0x75,1,0x95,8,0x81,2,0x75,8,0x95,1,0x81,3,
    0x19,0,0x29,0xFF,0x15,0,0x26,0xFF,0,
    0x75,8,0x95,6,0x81,0,
    0x05,8,0x19,1,0x29,5,0x75,1,0x95,5,0x91,2,
    0x75,3,0x95,1,0x91,3,0xC0
};

/* 接口1保留无线报告ID2..5；鼠标为按钮、X、Y、滚轮4字节。 */
static const uint8_t s_report_desc[] = {
    0x05,1,0x09,6,0xA1,1,0x85,2,
    0x05,7,0x15,0,0x25,1,0x75,1,0x95,8,
    0x19,0xE0,0x29,0xE7,0x81,2,
    0x19,0,0x29,239,0x95,240,0x81,2,0xC0,
    0x05,1,0x09,2,0xA1,1,0x85,3,0x09,1,0xA1,0,
    0x05,9,0x19,1,0x29,8,0x15,0,0x25,1,0x75,1,0x95,8,0x81,2,
    0x05,1,0x09,0x30,0x09,0x31,0x09,0x38,
    0x15,0x81,0x25,0x7F,0x75,8,0x95,3,0x81,6,0xC0,0xC0,
    0x05,0x0C,0x09,1,0xA1,1,0x85,4,
    0x19,0,0x2A,0xFF,0x7F,0x15,0,0x26,0xFF,0x7F,
    0x75,16,0x95,1,0x81,0,0xC0,
    0x05,1,0x09,0x80,0xA1,1,0x85,5,
    0x19,0x81,0x29,0x83,0x15,0,0x26,0x83,0,0x75,8,0x95,1,0x81,0,0xC0
};

static const uint8_t s_raw_desc[] = {
    0x06,0x60,0xFF,0x09,0x61,0xA1,1,
    0x15,0,0x26,0xFF,0,0x75,8,0x95,32,
    0x09,0x62,0x81,2,0x95,32,0x09,0x63,0x91,2,0xC0
};

#define HID_DESC(n) 9,0x21,0x11,1,0,1,0x22,sizeof(n),0
static const uint8_t s_hid_desc[][9] = {
    { HID_DESC(s_boot_desc) }, { HID_DESC(s_report_desc) }, { HID_DESC(s_raw_desc) }
};
static const uint8_t s_config_desc[] = {
    9,2,98,0,3,1,0,0xA0,50,
    9,4,0,0,1,3,1,1,0, HID_DESC(s_boot_desc),
    7,5,0x81,3,8,0,1,
    9,4,1,0,2,3,0,0,0, HID_DESC(s_report_desc),
    7,5,0x82,3,32,0,1, 7,5,0x02,3,8,0,1,
    9,4,2,0,2,3,0,0,0, HID_DESC(s_raw_desc),
    7,5,0x83,3,32,0,1, 7,5,0x03,3,32,0,1
};
static const uint8_t s_manufacturer[] = { 14,3,'3',0,'T',0,'h',0,'i',0,'h',0,'k',0 };
static const uint8_t s_product[] = {
    36,3,'W',0,'i',0,'r',0,'e',0,'l',0,'e',0,'s',0,'s',0,' ',0,
    'R',0,'e',0,'c',0,'e',0,'i',0,'v',0,'e',0,'r',0
};
static const uint8_t s_language[] = {4,3,9,4};

typedef struct {
    uint8_t data[USB_RAW_QUEUE_DEPTH][USB_RAW_REPORT_SIZE];
    volatile uint8_t head;
    volatile uint8_t count;
} raw_queue_t;

static raw_queue_t s_raw_in;
static raw_queue_t s_raw_out;
static volatile bool s_raw_busy;

#define HID_QUEUE_DEPTH 16u
static struct {
    uint8_t data[HID_QUEUE_DEPTH][32];
    uint8_t len[HID_QUEUE_DEPTH];
    uint8_t rid[HID_QUEUE_DEPTH];
    uint8_t head;
    uint8_t count;
    bool busy;
    uint8_t clear_mask;
} s_hid;
static volatile uint32_t s_hid_overflow;
static volatile uint32_t s_raw_in_overflow;
static volatile uint32_t s_raw_out_overflow;
static volatile uint32_t s_raw_out_backpressure;
static bool s_raw_blocked;

/* USB中断与主循环共享队列计数和INDEX，统一关中断保护。 */
static uint32_t usb_lock(void)
{
    uint32_t state = __get_PRIMASK();
    __disable_irq();
    return state;
}

static void usb_unlock(uint32_t state)
{
    __set_PRIMASK(state);
}

static bool raw_push(raw_queue_t *queue, const uint8_t *data)
{
    if (queue->count == USB_RAW_QUEUE_DEPTH) {
        return false;
    }
    memcpy(queue->data[(queue->head + queue->count) % USB_RAW_QUEUE_DEPTH],
           data, USB_RAW_REPORT_SIZE);
    queue->count++;
    return true;
}

static void raw_pop(raw_queue_t *queue)
{
    if (queue->count != 0u) {
        queue->head = (queue->head + 1u) % USB_RAW_QUEUE_DEPTH;
        queue->count--;
    }
}

static void raw_start(void)
{
    if (s_raw_busy || s_raw_in.count == 0u ||
        usbdev_get_device_configuration_num() == 0u) {
        return;
    }
    usb_selecet_endpoint(ENDPOINT_3);
    if (!usb_Endpoints_GET_TxPkrRdy()) {
        usb_write_fifo(ENDPOINT_3, s_raw_in.data[s_raw_in.head], USB_RAW_REPORT_SIZE);
        s_raw_busy = true;
        usb_Endpoints_SET_TxPktRdy();
    }
}

bool usb_hid_raw_in(const uint8_t *data, uint8_t len)
{
    bool accepted;
    uint32_t state;
    if (data == NULL || len != USB_RAW_REPORT_SIZE) {
        return false;
    }
    state = usb_lock();
    accepted = raw_push(&s_raw_in, data);
    if (!accepted) {
        s_raw_in_overflow++;
    }
    raw_start();
    usb_unlock(state);
    return accepted;
}

bool usb_hid_raw_out_peek(uint8_t data[USB_RAW_REPORT_SIZE])
{
    bool available;
    uint32_t state = usb_lock();
    available = s_raw_out.count != 0u;
    if (available) {
        memcpy(data, s_raw_out.data[s_raw_out.head], USB_RAW_REPORT_SIZE);
    }
    usb_unlock(state);
    return available;
}

void usb_hid_raw_out_release(void)
{
    uint32_t state = usb_lock();
    raw_pop(&s_raw_out);
    usb_unlock(state);
}

static const uint8_t s_hid_lengths[] = {0,8,31,4,2,1};

static void hid_enqueue(uint8_t rid, const uint8_t *data)
{
    uint8_t tail = (s_hid.head + s_hid.count) % HID_QUEUE_DEPTH;
    uint8_t offset = rid == 1u ? 0u : 1u;
    s_hid.rid[tail] = rid;
    s_hid.len[tail] = s_hid_lengths[rid] + offset;
    s_hid.data[tail][0] = rid;
    memcpy(s_hid.data[tail] + offset, data, s_hid_lengths[rid]);
    s_hid.count++;
}

static void hid_poll(void)
{
    enum_Endpoint_t endpoint;
    if (usbdev_get_device_configuration_num() == 0u) {
        return;
    }
    if (s_hid.busy) {
        endpoint = s_hid.rid[s_hid.head] == 1u ? ENDPOINT_1 : ENDPOINT_2;
        usb_selecet_endpoint(endpoint);
        if (usb_Endpoints_GET_TxPkrRdy()) {
            return;
        }
        s_hid.busy = false;
        s_hid.head = (s_hid.head + 1u) % HID_QUEUE_DEPTH;
        s_hid.count--;
    }
    /* 溢出后先排完已接收报告，再逐RID安全清键；不覆盖已有队列。 */
    if (s_hid.count == 0u && s_hid.clear_mask != 0u) {
        const uint8_t zero[31] = {0};
        for (uint8_t rid = 1; rid <= 5; rid++) {
            if (s_hid.clear_mask & (1u << rid)) {
                hid_enqueue(rid, zero);
            }
        }
        s_hid.clear_mask = 0u;
    }
    if (s_hid.count != 0u) {
        endpoint = s_hid.rid[s_hid.head] == 1u ? ENDPOINT_1 : ENDPOINT_2;
        usb_selecet_endpoint(endpoint);
        if (!usb_Endpoints_GET_TxPkrRdy()) {
            usb_write_fifo(endpoint, s_hid.data[s_hid.head], s_hid.len[s_hid.head]);
            s_hid.busy = true;
            usb_Endpoints_SET_TxPktRdy();
        }
    }
}

static void raw_receive(void)
{
    uint8_t buf[USB_RAW_REPORT_SIZE];
    uint8_t count;
    usb_selecet_endpoint(ENDPOINT_3);
    if (!usb_Endpoints_GET_RxPktRdy()) {
        return;
    }
    count = usb_Endpoints_get_RxCount();
    if (count == USB_RAW_REPORT_SIZE && s_raw_out.count == USB_RAW_QUEUE_DEPTH) {
        if (!s_raw_blocked) {
            s_raw_out_backpressure++;
            s_raw_blocked = true;
        }
        /* 保留RxPktRdy，屏蔽重复中断；主循环腾位后再读入并ACK。 */
        usb_RxInt_Disable(ENDPOINT_3);
        return;
    }
    if (count == USB_RAW_REPORT_SIZE) {
        usb_read_fifo(ENDPOINT_3, buf, count);
        if (!raw_push(&s_raw_out, buf)) {
            s_raw_out_overflow++;
        }
    } else {
        s_raw_out_overflow++;
    }
    usb_Endpoints_FlushRxFIFO();
    s_raw_blocked = false;
    usb_RxInt_Enable(ENDPOINT_3);
}

void usb_hid_raw_poll(void)
{
    uint32_t state = usb_lock();
    hid_poll();
    usb_selecet_endpoint(ENDPOINT_3);
    if (s_raw_busy && !usb_Endpoints_GET_TxPkrRdy()) {
        s_raw_busy = false;
        raw_pop(&s_raw_in);
    }
    raw_receive();
    raw_start();
    usb_unlock(state);
}

bool usb_hid_send_report(uint8_t rid, const uint8_t *data, uint8_t len)
{
    uint32_t state;
    bool accepted;
    if (data == NULL || rid == 0u || rid > 5u || len != s_hid_lengths[rid]) {
        return false;
    }
    state = usb_lock();
    hid_poll();
    accepted = s_hid.count < HID_QUEUE_DEPTH && s_hid.clear_mask == 0u;
    if (accepted) {
        hid_enqueue(rid, data);
        hid_poll();
    } else {
        s_hid_overflow++;
        s_hid.clear_mask = 0x3Eu;
    }
    usb_unlock(state);
    return accepted;
}

void usb_hid_link_disconnected(void)
{
    uint32_t state = usb_lock();
    /* 普通HID保留已接受报告，队尾安排一次全清；Raw事务不得跨连接。 */
    s_hid.clear_mask = 0x3Eu;
    memset(&s_raw_in, 0, sizeof(s_raw_in));
    memset(&s_raw_out, 0, sizeof(s_raw_out));
    s_raw_busy = false;
    s_raw_blocked = false;
    usb_selecet_endpoint(ENDPOINT_3);
    usb_Endpoints_FlushTxFIFO();
    usb_Endpoints_FlushRxFIFO();
    usb_RxInt_Enable(ENDPOINT_3);
    hid_poll();
    usb_unlock(state);
}

void usb_hid_get_diagnostics(uint32_t counters[4])
{
    uint32_t state = usb_lock();
    counters[0] = s_hid_overflow;
    counters[1] = s_raw_in_overflow;
    counters[2] = s_raw_out_overflow;
    counters[3] = s_raw_out_backpressure;
    usb_unlock(state);
}

uint8_t usb_hid_led_state(void)
{
    return s_led_state;
}

uint8_t usb_hid_take_led_change(void)
{
    uint32_t state = usb_lock();
    uint8_t changed = s_led_changed;
    s_led_changed = 0u;
    usb_unlock(state);
    return changed;
}

static void usb_hid_SetReport_Out(void)
{
    uint8_t buf[USB_RAW_REPORT_SIZE];
    uint8_t count = usb_Endpoint0_get_RxCount();
    if (count <= sizeof(buf)) {
        usb_read_fifo(ENDPOINT_0, buf, count);
        if (s_control_interface == 2u && count == USB_RAW_REPORT_SIZE) {
            if (!raw_push(&s_raw_out, buf)) {
                s_raw_out_overflow++;
                usb_Endpoint0_SendStall();
            }
        } else if (s_control_interface == 0u && count == 1u) {
            s_led_state = buf[0];
            s_led_changed = 1u;
        }
    }
    usb_Endpoint0_FlushFIFO();
    Endpoint_0_DataOut_Handler = NULL;
}

static void usb_hid_ClassRequest_Handler(usb_StandardRequest_t *req, usb_ReturnData_t *ret)
{
    static uint8_t protocol = 1;
    switch (req->bRequest) {
    case HID_GET_PROTOCOL:
        ret->DataBuffer = &protocol;
        ret->DataLength = 1;
        break;
    case HID_SET_PROTOCOL:
        protocol = req->wValue[0];
        break;
    case HID_SET_REPORT:
        if (req->wValue[1] == 2u && req->wValue[0] == 0u &&
            ((req->wIndex[0] == 0u && req->wLength[0] == 1u) ||
             (req->wIndex[0] == 2u && req->wLength[0] == USB_RAW_REPORT_SIZE))) {
            if (req->wIndex[0] == 2u && s_raw_out.count == USB_RAW_QUEUE_DEPTH) {
                s_raw_out_overflow++;
                usb_Endpoint0_SendStall();
            } else {
                s_control_interface = req->wIndex[0];
                Endpoint_0_DataOut_Handler = usb_hid_SetReport_Out;
            }
        } else {
            usb_Endpoint0_SendStall();
        }
        break;
    case HID_GET_IDLE:
    case HID_SET_IDLE:
        usb_Endpoint0_SendStall();
        break;
    default: break;
    }
}

static void usb_hid_StandardClassRequest_Handler(usb_StandardRequest_t *req, usb_ReturnData_t *ret)
{
    uint8_t interface = req->wIndex[0];
    if (interface > 2u) {
        usb_Endpoint0_SendStall();
        return;
    }
    if (req->wValue[1] == DESCRIPTOR_HID) {
        ret->DataBuffer = (uint8_t *)s_hid_desc[interface];
        ret->DataLength = 9;
    } else if (req->wValue[1] == DESCRIPTOR_HID_REPORT) {
        switch (interface) {
        case 0: ret->DataBuffer = (uint8_t *)s_boot_desc; ret->DataLength = sizeof(s_boot_desc); break;
        case 1: ret->DataBuffer = (uint8_t *)s_report_desc; ret->DataLength = sizeof(s_report_desc); break;
        case 2: ret->DataBuffer = (uint8_t *)s_raw_desc; ret->DataLength = sizeof(s_raw_desc); break;
        }
    }
}

void usb_hid_Endpoints_Handler(uint8_t rx, uint8_t tx)
{
    uint8_t buf[64];
    uint8_t count;
    if ((tx & (1u << ENDPOINT_3)) && s_raw_busy) {
        usb_selecet_endpoint(ENDPOINT_3);
        if (!usb_Endpoints_GET_TxPkrRdy()) {
            s_raw_busy = false;
            raw_pop(&s_raw_in);
        }
    }
    if (rx & (1u << ENDPOINT_2)) {
        usb_selecet_endpoint(ENDPOINT_2);
        count = usb_Endpoints_get_RxCount();
        if (count <= sizeof(buf)) {
            usb_read_fifo(ENDPOINT_2, buf, count);
        }
        usb_Endpoints_FlushRxFIFO();
    }
    if (rx & (1u << ENDPOINT_3)) {
        raw_receive();
    }
    hid_poll();
    raw_start();
}

void usb_hid_init(void)
{
    bridge_fr_ble_flush_tx();
    memset(&s_raw_in, 0, sizeof(s_raw_in));
    memset(&s_raw_out, 0, sizeof(s_raw_out));
    s_raw_busy = false;
    s_raw_blocked = false;
    memset(&s_hid, 0, sizeof(s_hid));
    s_led_state = 0;
    s_led_changed = 0;
    usbdev_get_dev_desc((uint8_t *)USB_HID_DeviceDesc);
    usbdev_get_config_desc((uint8_t *)s_config_desc);
    usbdev_get_string_Manufacture((uint8_t *)s_manufacturer);
    usbdev_get_string_Product((uint8_t *)s_product);
    usbdev_get_string_LanuageID((uint8_t *)s_language);
    Endpoint_0_StandardClassRequest_Handler = usb_hid_StandardClassRequest_Handler;
    Endpoint_0_ClassRequest_Handler = usb_hid_ClassRequest_Handler;
    Endpoints_Handler = usb_hid_Endpoints_Handler;
    USB_Reset_Handler = usb_hid_init;

    usb_selecet_endpoint(ENDPOINT_1);
    usb_endpoint_Txfifo_config(0x08, 0);
    usb_TxMaxP_set(1);
    usb_selecet_endpoint(ENDPOINT_2);
    usb_endpoint_Txfifo_config(0x10, 2);
    usb_endpoint_Rxfifo_config(0x18, 0);
    usb_TxMaxP_set(4);
    usb_RxMaxP_set(1);
    usb_RxInt_Enable(ENDPOINT_2);
    usb_selecet_endpoint(ENDPOINT_3);
    usb_endpoint_Txfifo_config(0x20, 2);
    usb_endpoint_Rxfifo_config(0x28, 2);
    usb_TxMaxP_set(4);
    usb_RxMaxP_set(4);
    usb_RxInt_Enable(ENDPOINT_3);
    usb_TxInt_Enable(ENDPOINT_3);
    usb_SuspendDetectEn();
    usb_SingleInt_Enable(USB_INT_STATUS_SUSPEND);
    usb_SingleInt_Enable(USB_INT_STATUS_RESUME);
}
