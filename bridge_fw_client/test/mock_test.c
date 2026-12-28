/* 换模组验证：同一份 wb_kbd.c 链接到 test/mock_module.c。
 *
 * 断言点：
 *   1. 键盘层发出的 SET_MODE 使用假模组的命令码 0x81（键盘代码未改）；
 *   2. 假模组的 4 字节 STATUS 布局能被自动解析并驱动 wb_kbd 快照；
 *   3. 假模组 ACK 的字段顺序不同也能正确确认。
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "wb_kbd.h"
#include "wb_session.h"
#include "wb_frame.h"
#include "wb_board.h"
#include "host.h"
#include "quantum/keycode_config.h"

keymap_config_t keymap_config;

static host_driver_t *driver;
host_driver_t *host_get_driver(void) { return driver; }
void host_set_driver(host_driver_t *value) { driver = value; }

static uint32_t now;
static wb_frame_t sent[128];
static unsigned count;
static wb_frame_t inbox[8];
static unsigned inbox_n, inbox_i;
static wb_kbd_t kb;

static bool usb_present(void) { return false; }
const wb_board_config_t wb_board_config = {0};
const wb_board_ops_t wb_board_ops = {.usb_present = usb_present};

uint32_t wb_now_ms(void) { return now; }
void wb_uart_start(void) {}
void wb_uart_stop(void) {}
void wb_uart_restart(void) {}
void wb_uart_cancel_pending(void) {}
void wb_uart_note_rx(void) {}
uint32_t wb_uart_rx_age_ms(void) { return 0u; }
void clear_keyboard(void) {}
void raw_hid_receive(uint8_t *data, uint8_t len) { (void)data; (void)len; }

uint16_t wb_uart_send(uint8_t type, uint8_t seq, const uint8_t *pl, uint8_t len) {
    assert(count < 128);
    sent[count].type = type;
    sent[count].seq = seq;
    sent[count].len = len;
    memcpy(sent[count].payload, pl, len);
    ++count;
    return (uint16_t)(len + WB_FRAME_OVERHEAD);
}

bool wb_uart_poll(wb_frame_t *out) {
    if (inbox_i < inbox_n) {
        *out = inbox[inbox_i++];
        return true;
    }
    return false;
}

bool wb_kbd_board_usb_present(void) { return false; }
uint32_t wb_kbd_board_idle_elapsed_ms(void) { return 0u; }

/* 假模组 ACK 字段顺序：{status, type, seq}。 */
static void ack_last(void) {
    if (!count) { return; }
    wb_frame_t *f = &sent[count - 1];
    wb_frame_t ack = {.type = 0x23u, .len = 3u, .payload = {0u, f->type, f->seq}};
    inbox[inbox_n++] = ack;
}

static void step(uint32_t dt) {
    now += dt;
    wb_kbd_task(&kb);
    inbox_n = inbox_i = 0;
}

int main(void) {
    wb_kbd_cfg_t cfg = {0};
    assert(wb_kbd_init(&kb, &cfg));

    step(1);
    assert(count >= 1u);
    assert(sent[0].type == 0x22u);        /* 假模组命令帧类型 */
    assert(sent[0].payload[0] == 0x81u);  /* 假模组 SET_MODE 命令码 */

    /* 逐帧确认直到出现 GET_STATUS(0x86)。 */
    for (unsigned i = 0u; i < 20u && count; ++i) {
        ack_last();
        step(2);
        if (sent[count - 1].payload[0] == 0x86u) { break; }
    }
    assert(sent[count - 1].payload[0] == 0x86u);

    /* 初始GET_STATUS之后还有SET_MODE绑定的fresh探测，先确认该屏障。 */
    ack_last();
    step(2);
    ack_last();
    step(2);

    /* 注入假模组 4 字节 STATUS：BLE、槽1、已连接、电量80%。 */
    wb_frame_t st = {.type = 0x20u, .len = 4u, .payload = {0u, 0u, 1u, 80u}};
    inbox[inbox_n++] = st;
    step(2);

    assert(wb_kbd_linked(&kb));
    assert(wb_kbd_mode_get(&kb) == WB_KBD_MODE_BLE);
    assert(wb_kbd_batt_pct(&kb) == 80u);

    /* 清空在途帧后队列才空闲，ready 才能置位。 */
    for (unsigned i = 0u; i < 10u && !wb_tx_idle(); ++i) {
        ack_last();
        step(2);
    }
    assert(wb_kbd_ready(&kb));

    puts("PASS: mock module (0x81 command set) drives unchanged wb_kbd");
    return 0;
}
