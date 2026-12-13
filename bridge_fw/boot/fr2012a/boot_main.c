#include <string.h>
#include "boot_common.h"
#include "bridge_types.h"
#include "bridge_crc16.h"
#include "bridge_board.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_system.h"
#include "driver_flash.h"
#include "driver_gpio.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "co_math.h"
#if BRIDGE_BOARD_IS_DONGLE
#include "usb_core.h"
#include "usb_dev.h"
#include "usb_hid_user.h"
void usb_hid_send_QuDongData_report(uint8_t *report, uint8_t len);
#define FW_CHUNK_MAX 52u /* AA55(8) + offset(4) + data(52) = one 64B report. */
#else
#define FW_CHUNK_MAX 60u
#endif

#if defined(__GNUC__) && !defined(__ARMCC_VERSION)
/* SDK app_main installs these BLE-only hooks, but BOOT never starts BLE.
 * GNU --wrap avoids retaining the unused host/profile dependency graph;
 * the SDK startup, modem calibration and Flash hooks remain unchanged. */
void __wrap_rwble_hl_init_imp(void) {}
const void *__wrap_prf_itf_get_imp(uint16_t task_id)
{
    (void)task_id;
    return 0;
}
#endif

static uint32_t s_stack[FR_BOOT_STACK_SIZE / 4u] __attribute__((section("stack_section")));
const struct jump_table_version_t _jump_table_version __attribute__((section("jump_table_3"))) = {
    &s_stack[FR_BOOT_STACK_SIZE / 4u], 1u
};
const struct jump_table_image_t _jump_table_image __attribute__((section("jump_table_1"))) = {
    FR_BOOT_SIZE, IMAGE_TYPE_APP
};

static uint8_t s_rx[72];
static uint8_t s_count, s_expected;
static uint16_t s_image_crc;
static bool s_active, s_completed, s_reset_pending;
static volatile uint16_t s_head, s_tail;
static volatile bool s_overflow;
static uint8_t s_usb_queue[256];

void fr_boot_usb_receive(const uint8_t *data, uint16_t len)
{
    uint16_t head = s_head, i;
    if (!data || !len) return;
    if (len > (uint16_t)(255u - ((head - s_tail) & 255u))) {
        s_overflow = true;
        return;
    }
    for (i = 0; i < len; ++i) {
        s_usb_queue[head] = data[i];
        head = (uint16_t)((head + 1u) & 255u);
    }
    __DMB();
    s_head = head;
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

#if !BRIDGE_BOARD_IS_DONGLE
static void uart_start(void)
{
    UART_HandleTypeDef uart;
    memset(&uart, 0, sizeof(uart));
    __SYSTEM_UART0_CLK_ENABLE();
    __SYSTEM_UART0_CLK_SELECT_96M();
    system_regs->rst.uart0_rst = 0;
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_0, 0x04u);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_1, 0x04u);
    gpio_set_portpull(GPIO_A, 1u << GPIO_BIT_0, GPIO_PULLUP);
    uart.UARTx = Uart0;
    uart.Init.BaudRate = 921600u;
    uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    uart.Init.StopBits = UART_STOPBITS_1;
    uart.Init.Parity = UART_PARITY_NONE;
    uart.Init.FIFO_Mode = UART_FIFO_ENABLE;
    uart_init_ex(&uart);
    __UART_INT_RX_DISABLE(Uart0);
    NVIC_DisableIRQ(UART0_IRQn);
}
#endif

static void reply(uint8_t cmd, uint8_t seq, uint8_t flags, const uint8_t *payload, uint8_t len)
{
    uint8_t raw[64] = {0};
    uint16_t crc;
    raw[0] = 0xAAu; raw[1] = 0x55u; raw[2] = len;
    raw[3] = cmd; raw[4] = seq; raw[5] = flags;
    if (len) memcpy(raw + 6, payload, len);
    crc = bridge_crc16_ccitt(raw + 2, (uint16_t)(len + 4u));
    raw[6u + len] = (uint8_t)crc;
    raw[7u + len] = (uint8_t)(crc >> 8);
#if BRIDGE_BOARD_IS_DONGLE
    /* SDK sender silently drops a busy EP4: wait first with IRQs enabled.
     * Fixed 64B raw report (no report ID); zero padding is ignored by parser. */
    for (;;) {
        bool busy;
        __disable_irq();
        usb_selecet_endpoint(ENDPOINT_4);
        busy = usb_Endpoints_GET_TxPkrRdy();
        if (!busy) usb_hid_send_QuDongData_report(raw, sizeof(raw));
        __enable_irq();
        if (!busy) break;
    }
#else
    uint16_t i;
    for (i = 0; i < len + 8u; ++i) {
        while (!Uart0->USR.TFNF) {}
        Uart0->DATA_DLL.DATA = raw[i];
    }
#endif
}

static void result(uint8_t cmd, uint8_t seq, int rc)
{
    uint8_t error = rc == BRIDGE_ERR_PARAM ? BRIDGE_ECODE_PARAM :
                    rc == BRIDGE_ERR_CRC ? BRIDGE_ECODE_CRC : BRIDGE_ECODE_STATE;
    reply(cmd, seq, rc ? BRIDGE_FLAG_ERR : BRIDGE_FLAG_ACK, rc ? &error : 0, rc ? 1u : 0u);
}

static void dispatch(void)
{
    uint8_t cmd = s_rx[3], seq = s_rx[4], len = s_rx[2];
    const uint8_t *p = s_rx + 6;
    int rc = BRIDGE_OK;
    if (s_rx[5] & (BRIDGE_FLAG_ACK | BRIDGE_FLAG_ERR)) return;
    switch (cmd) {
    case CMD_PING:
        result(EVT_PONG, seq, BRIDGE_OK);
        return;
    case CMD_GET_VERSION: {
        const uint8_t version[3] = {0, 1, 0};
        reply(cmd, seq, BRIDGE_FLAG_ACK, version, sizeof(version));
        return;
    }
    case CMD_GET_STATUS: {
        const uint8_t state[5] = {5, 0, 0, 0, 0};
        reply(cmd, seq, BRIDGE_FLAG_ACK, state, sizeof(state));
        return;
    }
    case CMD_GET_MODE: {
        const uint8_t mode[3] = {5, 0, 0};
        reply(cmd, seq, BRIDGE_FLAG_ACK, mode, sizeof(mode));
        return;
    }
    case CMD_GET_WIRELESS_STATE: {
        const uint8_t state = BRIDGE_WL_OTA;
        reply(cmd, seq, BRIDGE_FLAG_ACK, &state, 1u);
        return;
    }
    case CMD_ENTER_BOOT:
        if (len) rc = BRIDGE_ERR_PARAM;
        else rc = fr_boot_request();
        break;
    case CMD_FW_BEGIN:
        if (len != 6u) rc = BRIDGE_ERR_PARAM;
        else {
            rc = fr_boot_begin(rd32(p));
            if (!rc) {
                const uint8_t chunk = FW_CHUNK_MAX;
                s_image_crc = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
                s_active = true;
                s_completed = false;
                reply(cmd, seq, BRIDGE_FLAG_ACK, &chunk, 1u);
                return;
            }
        }
        break;
    case CMD_FW_DATA:
        if (!s_active) rc = BRIDGE_ERR_STATE;
        else if (len <= 4u || len > FW_CHUNK_MAX + 4u) rc = BRIDGE_ERR_PARAM;
        else rc = fr_boot_write(rd32(p), p + 4, len - 4u);
        break;
    case CMD_FW_END:
        if (len) rc = BRIDGE_ERR_PARAM;
        else if (s_completed) rc = BRIDGE_OK;
        else if (!s_active) rc = BRIDGE_ERR_STATE;
        else rc = fr_boot_finish(s_image_crc);
        if (!rc) {
            s_active = false;
            s_completed = true;
            s_reset_pending = true;
        }
        break;
    case CMD_FW_ABORT:
        if (len) rc = BRIDGE_ERR_PARAM;
        else rc = fr_boot_abort();
        if (!rc) {
            s_active = false;
            s_reset_pending = fr_boot_app_valid();
        }
        break;
    default:
        rc = BRIDGE_ERR_PARAM;
        break;
    }
    result(cmd, seq, rc);
}

static void receive_byte(uint8_t b)
{
    if (!s_count) {
        if (b == 0xAAu) s_rx[s_count++] = b;
        return;
    }
    if (s_count == 1u) {
        if (b == 0x55u) s_rx[s_count++] = b;
        else if (b != 0xAAu) s_count = 0;
        return;
    }
    s_rx[s_count++] = b;
    if (s_count == 3u) {
        if (b > 64u) { s_count = 0; return; }
        s_expected = (uint8_t)(b + 8u);
    }
    if (s_count == s_expected) {
        uint16_t crc = (uint16_t)s_rx[s_count - 2u] | ((uint16_t)s_rx[s_count - 1u] << 8);
        if (crc == bridge_crc16_ccitt(s_rx + 2, (uint16_t)(s_count - 4u))) dispatch();
        s_count = 0;
    }
}

void user_main(void)
{
    pmu_sub_init();
    system_set_clock(5u);
    __SYSTEM_GPIO_CLK_ENABLE();
    (void)flash_init(FLASH_RD_TYPE_DUAL, FLASH_WR_TYPE_SINGLE);
    fr_boot_run();
#if BRIDGE_BOARD_IS_DONGLE
    __SYSTEM_USB_CLK_ENABLE();
    pmu_usb_pad_ctrl(1);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, PORTA4_FUNC_USB_DP);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, PORTA5_FUNC_USB_DM);
    usb_device_init();
    usb_hid_init();
    NVIC_ClearPendingIRQ(USBMCU_IRQn);
    NVIC_EnableIRQ(USBMCU_IRQn);
    __enable_irq();
    usb_DP_Pullup_Enable();
#else
    uart_start();
#endif
    for (;;) {
#if BRIDGE_BOARD_IS_DONGLE
        if (s_overflow) {
            __disable_irq();
            s_tail = s_head;
            s_overflow = false;
            s_count = 0;
            __enable_irq();
        }
        while (s_tail != s_head) {
            uint8_t b = s_usb_queue[s_tail];
            __DMB();
            s_tail = (uint16_t)((s_tail + 1u) & 255u);
            receive_byte(b);
        }
#else
        while (Uart0->USR.RFNE) {
            uint8_t b = (uint8_t)Uart0->DATA_DLL.DATA;
            (void)Uart0->LSR.LSR_DWORD;
            receive_byte(b);
        }
#endif
        if (s_reset_pending) {
#if BRIDGE_BOARD_IS_DONGLE
            /* Keep USB IRQ running while the host consumes END/ABORT ACK. */
            co_delay_100us(1000u);
#else
            while (!Uart0->USR.TFE) {}
            co_delay_100us(3u);
#endif
            fr_boot_reset();
        }
    }
}
