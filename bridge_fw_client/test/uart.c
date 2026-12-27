#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "wb_board.h"
#include "wb_fr2012.h"
#include "wb_transport.h"
#include "ch.h"

const wb_board_config_t wb_board_config = {0};
const wb_board_ops_t wb_board_ops = {0};
int SD1;
static uint32_t now;
static size_t limit, writes, stops;
static uint8_t wire[WB_FRAME_MAX];
static size_t wire_len;
static int rx = Q_TIMEOUT;
uint32_t chVTGetSystemTime(void) { return now; }
void chThdSleep(uint32_t ms) { now += ms; }
void sdStart(void *driver, const SerialConfig *config) { (void)driver; (void)config; }
void sdStop(void *driver) { (void)driver; ++stops; }
int sdGetTimeout(void *driver, uint32_t timeout) {
    (void)driver; (void)timeout;
    int result = rx; rx = Q_TIMEOUT; return result;
}
size_t chnWriteTimeout(void *driver, const uint8_t *data, size_t len, uint32_t timeout) {
    (void)driver; (void)timeout; ++writes;
    size_t n = len < limit ? len : limit;
    assert(wire_len + n <= sizeof(wire));
    memcpy(&wire[wire_len], data, n); wire_len += n; return n;
}
static void cancelled_partial(uint32_t start) {
    uint8_t old[32]; memset(old, 0xA5, sizeof(old));
    uint8_t pl[] = {WB_CMD_SET_MODE, 1, WB_WIRE_MODE_BLE};
    uint8_t expected[WB_FRAME_MAX];
    uint16_t n = wb_encode(expected, sizeof(expected), WB_TYPE_COMMAND, 9, pl, sizeof(pl));
    now = start; limit = 7; wire_len = 0;
    assert(!wb_uart_send(WB_TYPE_RAW, 8, old, sizeof(old)) && wire_len == 7);
    wb_uart_cancel_pending();
    size_t before = writes;
    limit = WB_FRAME_MAX; wire_len = 0;
    now = start + 24u;
    wb_uart_cancel_pending(); /* no pending frame: must not extend guard */
    assert(!wb_uart_send(WB_TYPE_COMMAND, 9, pl, sizeof(pl)) && writes == before);
    rx = WB_SOF0; wb_frame_t f;
    assert(!wb_uart_poll(&f) && rx == Q_TIMEOUT && stops == 0);
    now = start + 25u;
    assert(wb_uart_send(WB_TYPE_COMMAND, 9, pl, sizeof(pl)) == n);
    assert(wire_len == n && !memcmp(wire, expected, n) && stops == 0);
}
int main(void) {
    wb_uart_start();
    now = 100; limit = WB_FRAME_MAX;
    wb_uart_cancel_pending();
    assert(wb_uart_send(WB_TYPE_COMMAND, 1, NULL, 0) == WB_FRAME_OVERHEAD);
    wire_len=0; /* 收到ACK后的下一帧无固定5ms等待。 */
    assert(wb_uart_send(WB_TYPE_RAW, 2, NULL, 0) == WB_FRAME_OVERHEAD);
    cancelled_partial(200u);
    cancelled_partial(UINT32_MAX - 10u);
    now=500; limit=4; wire_len=0;
    assert(!wb_uart_send(WB_TYPE_RAW,3,(uint8_t[]){1,2,3,4},4));
    wb_uart_restart(); assert(stops==1);
    wire_len=0; limit=WB_FRAME_MAX; now=524;
    assert(!wb_uart_send(WB_TYPE_RAW,3,NULL,0));
    now=525; assert(wb_uart_send(WB_TYPE_RAW,3,NULL,0)==WB_FRAME_OVERHEAD);
    wb_uart_stop();
    assert(stops == 2u);
    size_t before = writes;
    assert(!wb_uart_send(WB_TYPE_RAW, 4u, NULL, 0u) && writes == before);
    wb_frame_t f;
    assert(!wb_uart_poll(&f));
    wb_uart_start();
    wire_len = 0u;
    assert(wb_uart_send(WB_TYPE_RAW, 4u, NULL, 0u) == WB_FRAME_OVERHEAD);
    puts("PASS: real UART partial cancellation, 25ms guard, wraparound, RX preserved");
    return 0;
}
