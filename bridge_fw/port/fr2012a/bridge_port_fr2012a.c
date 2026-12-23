/* FR2012A 芯片适配层：实现 hal/bridge_port.h
 *
 * 本文件不含任何 SDK 头：硬件原语全部经 bridge_fr2012a_sdk.h，
 * BLE/USB 经 bridge_ble_fr2012a.h / bridge_usb_fr2012a.h。
 */
#include <string.h>

#include "bridge_port.h"
#include "bridge_chip.h"
#include "bridge_fr2012a_sdk.h"
#include "bridge_ble_fr2012a.h"
#include "bridge_usb_fr2012a.h"
#include "bridge_fr2012a.h"
#include "bridge_config.h"
#include "bridge_log.h"
#include "bridge_types.h"
#include "bridge_mode.h"
#include "bridge_app.h"
#include "bridge_cfg.h"
#include "bridge_board.h"

#define BRIDGE_MOD_PORT "port"

/* ============================ 时间 ============================ */

uint32_t port_millis(void)
{
    return sdk_millis();
}

void port_delay_ms(uint32_t ms)
{
    sdk_delay_ms(ms);
}

/* ============================ NV（4KB 扇区读-改-写） ============================ */

#define NV_BASE        0x7A000u
#define NV_SECTOR_SIZE 0x1000u
#define NV_SLOT_SIZE   64u
#define NV_SLOT_MAX    (NV_SECTOR_SIZE / NV_SLOT_SIZE)

static uint8_t s_nv_sector[NV_SECTOR_SIZE] __attribute__((aligned(4)));

static uint32_t nv_addr(uint16_t id)
{
    return NV_BASE + ((uint32_t)id * NV_SLOT_SIZE);
}

int port_nv_read(uint16_t id, void *buf, uint16_t len)
{
    if (buf == 0 || len > NV_SLOT_SIZE || id >= NV_SLOT_MAX) {
        return BRIDGE_ERR_PARAM;
    }
    return (sdk_flash_read(nv_addr(id), buf, len) == 0) ? BRIDGE_OK
                                                        : BRIDGE_ERR_IO;
}

int port_nv_write(uint16_t id, const void *buf, uint16_t len)
{
    uint16_t off;
    uint8_t verify[NV_SLOT_SIZE] __attribute__((aligned(4)));

    if (buf == 0 || len > NV_SLOT_SIZE || id >= NV_SLOT_MAX) {
        return BRIDGE_ERR_PARAM;
    }
    if (sdk_flash_read(NV_BASE, s_nv_sector, NV_SECTOR_SIZE) != 0) {
        return BRIDGE_ERR_IO;
    }
    off = (uint16_t)(id * NV_SLOT_SIZE);
    memcpy(&s_nv_sector[off], buf, len);
    if (sdk_flash_erase(NV_BASE, NV_SECTOR_SIZE) != 0) {
        return BRIDGE_ERR_IO;
    }
    if (sdk_flash_write(NV_BASE, s_nv_sector, NV_SECTOR_SIZE) != 0) {
        return BRIDGE_ERR_IO;
    }
    for (off = 0u; off < NV_SECTOR_SIZE; off += NV_SLOT_SIZE) {
        if (sdk_flash_read(NV_BASE + off, verify, sizeof(verify)) != 0 ||
            memcmp(verify, &s_nv_sector[off], sizeof(verify)) != 0) {
            return BRIDGE_ERR_IO;
        }
    }
    return BRIDGE_OK;
}

/* ============================ 日志（UART2/UART0 TX，按板选择） ============================ */

void port_log_write(const char *s, uint16_t len)
{
    static bool ready;

    if (s == 0 || len == 0u) {
        return;
    }
    if (!ready) {
        sdk_dbg_uart_init(BRIDGE_LOG_BAUD);
        ready = true;
    }
    sdk_dbg_uart_write((const uint8_t *)s, len);
}

/* ============================ GPIO ============================ */

void port_gpio_init(void)
{
#if BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_out_init(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, false);
    sdk_gpio_in_pullup(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM);
#else
    sdk_gpio_out_init(BRIDGE_PIN_WAKE_PORT, BRIDGE_PIN_WAKE_NUM, false);
    sdk_gpio_in_pullup(BRIDGE_PIN_NRESET_PORT, BRIDGE_PIN_NRESET_NUM);
#endif
}

void port_gpio_set_wake(bool active)
{
#if !BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_WAKE_PORT, BRIDGE_PIN_WAKE_NUM, active);
#else
    (void)active;
#endif
}

void port_gpio_set_link(bool connected)
{
#if BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, connected);
#else
    (void)connected;
#endif
}

/* ============================ 射频 ============================ */

int port_radio_init(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_start(mode);
}

int port_radio_deinit(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_stop();
    return BRIDGE_OK;
}

int port_radio_send(uint8_t mode, const uint8_t *payload, uint8_t len)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_send(payload, len);
}

bool port_radio_is_connected(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return false;
    }
    return bridge_fr_ble_is_connected();
}

uint8_t port_radio_protocol_ver(uint8_t mode)
{
    (void)mode;
    return 1u;
}

int port_radio_pair_start(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_pair_start();
    return BRIDGE_OK;
}

int port_radio_pair_stop(uint8_t mode)
{
    (void)mode;
    /* 广播/扫描由模式事务统一停止，配对窗口结束无需额外动作 */
    return BRIDGE_OK;
}

int port_radio_adv_resume(uint8_t mode)
{
    if ((mode != BRIDGE_RADIO_BLE) && (mode != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }
    /* 两种模式都靠广播/扫描重建链路：恢复可发现性，但不清绑定 */
    return bridge_fr_ble_start(mode);
}

int port_radio_connect_profile(uint8_t mode, uint8_t profile)
{
    (void)mode;
    (void)profile;
    return BRIDGE_OK;
}

int port_radio_unpair(uint8_t mode, uint8_t profile)
{
    (void)mode;
    (void)profile;
    bridge_fr_ble_unpair();
    return BRIDGE_OK;
}

int port_radio_set_report_period_ms(uint8_t mode, uint16_t ms)
{
    if ((mode != BRIDGE_RADIO_BLE) && (mode != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }
    if (ms == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    /* 本芯片两种无线模式共用 BLE 链路：ms → 连接间隔（下限 7.5ms） */
    return bridge_fr_ble_set_interval_ms(ms);
}

int port_radio_diag(uint8_t *out, uint8_t *out_len)
{
    (void)out;
    (void)out_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

int port_hid_diag(uint8_t *out, uint8_t *out_len)
{
    (void)out;
    (void)out_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

int port_ble_slots(uint8_t out[5])
{
    (void)out;
    return BRIDGE_ERR_UNSUPPORTED;
}

int port_tunnel_send(uint8_t kind, const uint8_t *payload, uint8_t len)
{
#if BRIDGE_BOARD_IS_DONGLE
    /* 接收器：主机 VIA Raw HID（EP3 OUT）经私有桥 RAW 帧发给模组，
     * 模组再以 UART TYPE_RAW 透传给键盘主控。 */
    if (kind != BRIDGE_TUNNEL_USB) {
        return BRIDGE_ERR_UNSUPPORTED;
    }
    return bridge_fr_ble_send_raw(payload, len);
#else
    (void)kind;
    (void)payload;
    (void)len;
    return BRIDGE_ERR_UNSUPPORTED;
#endif
}

int port_set_name(uint8_t target, const uint8_t *name, uint8_t len)
{
#if BRIDGE_BOARD_IS_DONGLE
    if (target == BRIDGE_NAME_TARGET_USB) {
        /* 立即替换产品名字符串描述符并重新枚举 */
        return bridge_usb_fr2012a_set_name(name, len);
    }
    if (target == BRIDGE_NAME_TARGET_USB_MANUFACTURER) {
        /* 立即替换厂商名字符串描述符并重新枚举 */
        return bridge_usb_fr2012a_set_manufacturer(name, len);
    }
    return BRIDGE_ERR_UNSUPPORTED;
#else
    if (target == BRIDGE_NAME_TARGET_BLE) {
        bridge_fr_ble_set_name(name, len);
        return BRIDGE_OK;
    }
    return BRIDGE_ERR_UNSUPPORTED;
#endif
}

int port_set_usb_ids(uint16_t vid, uint16_t pid)
{
#if BRIDGE_BOARD_IS_DONGLE
    /* 立即改写设备描述符的 idVendor/idProduct 并重新枚举 */
    return bridge_usb_fr2012a_set_ids(vid, pid);
#else
    (void)vid;
    (void)pid;
    return BRIDGE_ERR_UNSUPPORTED;  /* 键盘侧无 USB：由 core 中继给接收器 */
#endif
}

bool port_is_dongle(void)
{
    return BRIDGE_BOARD_IS_DONGLE != 0;
}

int port_chip_get_mac(uint8_t mac[6])
{
    return (sdk_mac_get(mac) == 0) ? BRIDGE_OK : BRIDGE_ERR_IO;
}

int port_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power)
{
    (void)mode;
    (void)channel;
    (void)power;
    return BRIDGE_ERR_UNSUPPORTED;
}

/* ============================ 固件升级（FR2012A v1 不支持） ============================ */

int port_fw_begin(uint32_t total_len)
{
    (void)total_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

int port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len)
{
    (void)offset;
    (void)d;
    (void)len;
    return BRIDGE_ERR_UNSUPPORTED;
}

void port_fw_finish(uint32_t crc)
{
    (void)crc;
}

void port_fw_abort(void)
{
}

/* ============================ 电源 / 系统 ============================ */

bool port_vbus_present(void)
{
    return false;   /* 同 CH58x：VBUS 由 SK32 检测 */
}

void port_enter_bootloader(void)
{
    sdk_enter_bootloader();
}

void port_reset(void)
{
    sdk_reset();
}

void port_on_leds(uint8_t led_state)
{
    /* 接收器 LED 在 port_gpio_set_link 处理，这里无需额外动作 */
    (void)led_state;
}

/* ============================ 芯片入口 ============================ */

void bridge_chip_poll(void)
{
    /* BLE 链路维护 → USB(Dongle) → core 主循环 */
    bridge_fr_ble_poll();
#if BRIDGE_BOARD_IS_DONGLE
    bridge_usb_fr2012a_poll();
#endif
    bridge_app_poll();
    /* 5 秒看门狗：每轮主循环喂狗，任一环节卡死超过超时即复位恢复。 */
    sdk_wdt_feed();
}

/* ============================ BLE 层 → core 上抛 ============================ */

static bool s_radio_connected;

void bridge_fr2012a_set_connected(bool on)
{
    s_radio_connected = on;
}

bool bridge_fr2012a_connected(void)
{
    return s_radio_connected;
}

void bridge_fr2012a_radio_evt(uint8_t evt)
{
    if ((evt != BRIDGE_RADIO_EVT_CONNECTED) && (evt != BRIDGE_RADIO_EVT_PAIRED) &&
        (evt != BRIDGE_RADIO_EVT_DISCONNECTED) && (evt != BRIDGE_RADIO_EVT_PAIR_FAILED)) {
        return;
    }
#if BRIDGE_BOARD_IS_DONGLE
    if (evt == BRIDGE_RADIO_EVT_DISCONNECTED) {
        /* core只清自身无线缓存，端口直送USB的报告须在本地清键。 */
        bridge_usb_fr2012a_link_disconnected();
    }
#endif
    bridge_mode_on_radio_event(evt);
}

#if BRIDGE_BOARD_IS_DONGLE
#define FR_FRAME_COMMAND        0x22u
#define FR_CMD_USB_NAME         0x44u
#define FR_CMD_USB_IDS          0x45u
#define FR_CMD_USB_MANUFACTURER 0x4Fu

typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[FR_FRAME_MAX - 10u];
} fr_command_t;

static fr_command_t s_command;
static fr_command_t s_last_success;
static bool s_command_pending;
static bool s_command_done;
static bool s_last_success_valid;
static uint8_t s_command_status;

static uint8_t fr_command_validate(const uint8_t *data, uint8_t len)
{
    bool non_space = false;
    if (len < 2u || data[1] != len - 2u) {
        return 2u;
    }
    if (data[0] == FR_CMD_USB_NAME || data[0] == FR_CMD_USB_MANUFACTURER) {
        if (len < 3u || len > BRIDGE_NAME_MAX + 2u) {
            return 2u;
        }
        for (uint8_t i = 2u; i < len; i++) {
            if (data[i] < 0x20u || data[i] > 0x7Eu) {
                return 2u;
            }
            if (data[i] != 0x20u) {
                non_space = true;
            }
        }
        return non_space ? 0u : 2u;
    }
    if (data[0] == FR_CMD_USB_IDS && len == 6u && data[1] == 4u &&
        (data[2] != 0u || data[3] != 0u) &&
        (data[4] != 0u || data[5] != 0u)) {
        return 0u;
    }
    return 2u;
}

void bridge_fr2012a_command_poll(void)
{
    int rc;
    if (!s_command_pending) {
        return;
    }
    if (!s_command_done) {
        if (s_last_success_valid && s_command.type == s_last_success.type &&
            s_command.seq == s_last_success.seq && s_command.len == s_last_success.len &&
            memcmp(s_command.payload, s_last_success.payload, s_command.len) == 0) {
            s_command_status = 0u;
        } else if (s_command_status == 0u) {
            uint8_t nlen = (uint8_t)(s_command.len - 2u);
            if (s_command.payload[0] == FR_CMD_USB_NAME) {
                bool same = (bridge_cfg_usb_name_len() == nlen) &&
                            (memcmp(bridge_cfg_usb_name(), s_command.payload + 2, nlen) == 0);
                rc = bridge_cfg_set_name(BRIDGE_NAME_TARGET_USB,
                                         s_command.payload + 2, nlen);
                if (rc == BRIDGE_OK && !same) {
                    rc = port_set_name(BRIDGE_NAME_TARGET_USB,
                                       s_command.payload + 2, nlen);
                }
            } else if (s_command.payload[0] == FR_CMD_USB_MANUFACTURER) {
                bool same = (bridge_cfg_usb_manufacturer_len() == nlen) &&
                            (memcmp(bridge_cfg_usb_manufacturer(), s_command.payload + 2, nlen) == 0);
                rc = bridge_cfg_set_usb_manufacturer(s_command.payload + 2, nlen);
                if (rc == BRIDGE_OK && !same) {
                    rc = port_set_name(BRIDGE_NAME_TARGET_USB_MANUFACTURER,
                                       s_command.payload + 2, nlen);
                }
            } else if (s_command.payload[0] == FR_CMD_USB_IDS) {
                uint16_t vid = (uint16_t)(s_command.payload[2] |
                                         ((uint16_t)s_command.payload[3] << 8));
                uint16_t pid = (uint16_t)(s_command.payload[4] |
                                         ((uint16_t)s_command.payload[5] << 8));
                const bridge_cfg_t *cfg = bridge_cfg_get();
                bool same = (cfg->usb_vid == vid) && (cfg->usb_pid == pid);
                rc = bridge_cfg_set_usb_ids(vid, pid);
                if (rc == BRIDGE_OK && !same) {
                    rc = port_set_usb_ids(vid, pid);
                }
            } else {
                rc = BRIDGE_ERR_PARAM;
            }
            s_command_status = (rc == BRIDGE_OK) ? 0u : 7u;
            if (s_command_status == 0u) {
                s_last_success = s_command;
                s_last_success_valid = true;
            }
        }
        s_command_done = true;
    }
    /* 完成结果未进 FIFO 前仍占槽，重试只发 ACK，不再写 Flash/重枚举。 */
    if (bridge_fr_ble_send_ack(s_command.type, s_command.seq,
                               s_command_status) == BRIDGE_OK) {
        s_command_pending = false;
    }
}
#endif

void bridge_fr2012a_hid_in(const uint8_t *payload, uint8_t len)
{
    if (payload == 0 || len == 0u) {
        return;
    }

#if BRIDGE_BOARD_IS_DONGLE
    uint8_t size;
    uint32_t crc;
    if (len < 10u || len > FR_FRAME_MAX || payload[0] != 0xD3u ||
        payload[1] != 0x91u || payload[2] != 3u) {
        return;
    }
    size = payload[5];
    if ((uint16_t)size + 10u != len) {
        return;
    }
    crc = bridge_fr_frame_crc(payload + 2, size + 4u);
    for (uint8_t i = 0; i < 4u; i++) {
        if (payload[6u + size + i] != (uint8_t)(crc >> (8u * i))) {
            return;
        }
    }
    switch (payload[3]) {
    case FR_FRAME_COMMAND:
        if (!s_command_pending) {
            s_command.type = payload[3];
            s_command.seq = payload[4];
            s_command.len = size;
            memcpy(s_command.payload, payload + 6, size);
            s_command_status = fr_command_validate(payload + 6, size);
            s_command_done = false;
            s_command_pending = true;
        }
        break;
    case FR_FRAME_HID:
        if (size >= 3u && payload[7] == 0u && payload[8] == size - 3u) {
            int result = bridge_usb_fr2012a_send_report(payload[6], payload + 9, payload[8]);
            if (result != BRIDGE_OK) {
                LOG_W(BRIDGE_MOD_PORT, "wire HID rejected rid=%u len=%u result=%d", payload[6], payload[8], result);
            }
        } else {
            LOG_W(BRIDGE_MOD_PORT, "wire HID invalid flags or length");
        }
        break;
    case FR_FRAME_RAW:
        if (size == 32u) {
            int result = bridge_usb_fr2012a_raw_in(payload + 6, size);
            if (result != BRIDGE_OK) {
                LOG_W(BRIDGE_MOD_PORT, "wire Raw rejected result=%d", result);
            }
        }
        break;
    case FR_FRAME_STATUS:
        if (size == 8u && payload[10] <= 100u) {
            LOG_I(BRIDGE_MOD_PORT, "peer battery=%u state=%u", payload[10], payload[11]);
        }
        break;
    default: break;
    }
#else
    /* 键盘侧主机 Output Report 路径已随键盘目标移除 */
    (void)payload;
    if (len == 1u) {
        port_on_leds(payload[0]);
    }
#endif
}

void bridge_fr2012a_link_rx(const uint8_t *payload, uint8_t len)
{
    if (payload == 0 || len == 0u) {
        return;
    }

#if BRIDGE_BOARD_IS_DONGLE
    /* 接收器是下行帧的发起方，不处理对端下行帧 */
    bridge_fr2012a_hid_in(payload, len);
#else
    /* 本基线键盘端私有服务不接收旧式下行协议。 */
    (void)payload;
    (void)len;
#endif
}

