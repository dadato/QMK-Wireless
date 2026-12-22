#include "link_context.h"

#include <string.h>

#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "simple_gatt_service.h"
#include "os_timer.h"
#include "sys_utils.h"
#include "common_types.h"
#include "bond_store.h"
#include "platform_context.h"
#include "protocol_v2.h"

#include "config.h"

/*
 * Dongle 平台后端。复刻原版面向 central 的行为：
 * HDC_DIRECT 回连（2 秒 × 29 次重试）与 UNDIRECT 配对、
 * FFF0 GATT 服务，以及带 nb_report 信用的 protocol_v2 帧上报通道。
 */

#define DONGLE_ADV_RETRY_MAX 29u
#define DONGLE_ADV_RETRY_MS  2000u
#define DONGLE_SCAN_RSP_MAX  31u
#define DONGLE_DEVICE_NAME   "BLE HID MOUSE"

typedef char dongle_scan_rsp_capacity_check[
    (2u + sizeof(DONGLE_DEVICE_NAME) - 1u + 3u) <= DONGLE_SCAN_RSP_MAX ? 1 : -1];

static os_timer_t s_dongle_adv_timer;
static uint8_t s_dongle_adv_retry_count;
static dongle_bond_t s_dongle_bond;

static void dongle_adv_retry_cb(void *arg)
{
    (void)arg;
    if (++s_dongle_adv_retry_count < DONGLE_ADV_RETRY_MAX) {
        gap_start_advertising(0);
    } else {
        os_timer_stop(&s_dongle_adv_timer);
    }
}

static bool dongle_init(void)
{
    gap_security_param_t param;

    gap_bond_manager_init(BLE_BONDING_INFO_SAVE_ADDR,
                          BLE_REMOTE_SERVICE_SAVE_ADDR, 1, true);
    memset(&param, 0, sizeof(param));
    param.mitm = false;
    param.ble_secure_conn = false;
    param.io_cap = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
    param.pair_init_mode = GAP_PAIRING_MODE_WAIT_FOR_REQ;
    param.bond_auth = true;
    param.password = 0;
    gap_security_param_init(&param);

    os_timer_init(&s_dongle_adv_timer, dongle_adv_retry_cb, NULL);
    sp_gatt_add_service();
    return true;
}

static bool dongle_start_advertising(bool is_directed, bool is_pairing, uint16_t duration)
{
    uint8_t adv_data[] = {
        0x03, GAP_ADVTYPE_16BIT_MORE, 0xF0, 0xFF,
    };
    uint8_t scan_rsp_data[DONGLE_SCAN_RSP_MAX];
    uint8_t adv_rsp_len;
    gap_adv_param_t adv_param;

    (void)duration; /* 原版 SDK 调用里这个参数就是固定的 100 */

    memset(&adv_param, 0, sizeof(adv_param));
    adv_param.adv_addr_type = GAP_ADDR_TYPE_PUBLIC;
    adv_param.adv_chnl_map = GAP_ADV_CHAN_ALL;
    adv_param.adv_filt_policy = GAP_ADV_ALLOW_SCAN_ANY_CON_ANY;
    adv_param.adv_intv_min = 32;
    adv_param.adv_intv_max = 32;

    if (is_directed && !is_pairing) {
        /* HDC_DIRECT 定向回连已存的 central，2 秒 × 29 次重试。 */
        gap_mac_addr_t peer;
        adv_param.adv_mode = GAP_ADV_MODE_HDC_DIRECT;
        memset(&peer, 0, sizeof(peer));
        if (s_dongle_bond.bonded) {
            memcpy(peer.addr.addr, s_dongle_bond.peer_addr, 6u);
            peer.addr_type = s_dongle_bond.addr_type;
        }
        memcpy(&adv_param.peer_mac_addr, &peer, sizeof(gap_mac_addr_t));
        gap_set_advertising_param(&adv_param);
        s_dongle_adv_retry_count = 0u;
        os_timer_start(&s_dongle_adv_timer, DONGLE_ADV_RETRY_MS, 1);
    } else {
        /* UNDIRECT 配对：广播带 FFF0 服务 UUID 和设备名。 */
        const char name[] = DONGLE_DEVICE_NAME;
        adv_param.adv_mode = GAP_ADV_MODE_UNDIRECT;
        gap_set_advertising_param(&adv_param);

        adv_rsp_len = 0u;
        scan_rsp_data[adv_rsp_len++] = (uint8_t)(sizeof(name) - 1u + 1u);
        scan_rsp_data[adv_rsp_len++] = GAP_ADVTYPE_LOCAL_NAME_COMPLETE;
        memcpy(&scan_rsp_data[adv_rsp_len], name, sizeof(name) - 1u);
        adv_rsp_len += (uint8_t)(sizeof(name) - 1u);
        scan_rsp_data[adv_rsp_len++] = 0x02;
        scan_rsp_data[adv_rsp_len++] = GAP_ADVTYPE_POWER_LEVEL;
        scan_rsp_data[adv_rsp_len++] = 0u;
        gap_set_advertising_data(adv_data, sizeof(adv_data));
        gap_set_advertising_rsp_data(scan_rsp_data, adv_rsp_len);
    }
    gap_start_advertising(100);
    return true;
}

static bool dongle_stop_advertising(void)
{
    os_timer_stop(&s_dongle_adv_timer);
    gap_stop_advertising();
    return true;
}

/*
 * D-06：一旦连上就取消定向广播的重试定时器，
 * 否则它会对着一条已经建立的链路反复调 gap_start_advertising()。
 */
static bool dongle_on_connected(void)
{
    os_timer_stop(&s_dongle_adv_timer);
    s_dongle_adv_retry_count = 0u;
    return true;
}

static bool dongle_disconnect(uint8_t conidx)
{
    gap_disconnect_req(conidx);
    return true;
}

static bool dongle_send_report(const uint8_t *data, uint16_t length)
{
    /* 链路控制器已编码完整 protocol_v2 帧。 */
    if (length == 0u || length > 255u) {
        return false;
    }
    return dongle_mode_sent_data(data, (uint8_t)length) != 0u;
}

static bool dongle_clear_bond_info(void)
{
    memset(&s_dongle_bond, 0, sizeof(s_dongle_bond));
    bond_store_clear_dongle();
    return true;
}

static bool dongle_notify_battery(uint8_t percent)
{
    static uint8_t battery_seq;
    protocol_v2_frame_t frame;
    uint8_t outgoing[PROTOCOL_V2_HEADER_SIZE + 8u + PROTOCOL_V2_CRC_SIZE];
    device_state_t *device = &app_get_context()->device;
    uint16_t length;

    if (percent > 100u) {
        return false;
    }
    memset(&frame, 0, sizeof(frame));
    frame.type = PROTOCOL_V2_TYPE_STATUS;
    frame.seq = battery_seq++;
    frame.payload_len = 8u;
    frame.payload[0] = (uint8_t)device->mode;
    frame.payload[1] = device->channel;
    frame.payload[2] = (uint8_t)device->link_state;
    frame.payload[3] = device->led_mask;
    frame.payload[4] = percent;
    frame.payload[5] = device->battery_state;
    frame.payload[6] = (uint8_t)device->link_intent;
    frame.payload[7] = device->status_seq;
    length = protocol_v2_encode(&frame, outgoing, sizeof(outgoing));
    return length != 0u && dongle_mode_sent_data(outgoing, (uint8_t)length) != 0u;
}

static bool dongle_store_bond_info(const uint8_t peer_address[6])
{
    memset(&s_dongle_bond, 0, sizeof(s_dongle_bond));
    memcpy(s_dongle_bond.peer_addr, peer_address, 6u);
    s_dongle_bond.bonded = true;
    return bond_store_save_dongle(&s_dongle_bond);
}

static bool dongle_load_bond_info(uint8_t peer_address[6], bool *is_bonded)
{
    if (is_bonded == NULL) {
        return false;
    }
    if (!bond_store_load_dongle(&s_dongle_bond)) {
        *is_bonded = false;
        return false;
    }
    memcpy(peer_address, s_dongle_bond.peer_addr, 6u);
    *is_bonded = true;
    return true;
}

const link_dongle_backend_t platform_dongle_backend = {
    dongle_init,
    dongle_start_advertising,
    dongle_stop_advertising,
    dongle_on_connected,
    dongle_disconnect,
    dongle_send_report,
    dongle_store_bond_info,
    dongle_load_bond_info,
    dongle_clear_bond_info,
    dongle_notify_battery,
};
