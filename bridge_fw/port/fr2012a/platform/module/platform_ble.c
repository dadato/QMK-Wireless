#include "link_context.h"

#include <string.h>

#include "platform_context.h"
#include "gap_api.h"
#include "gatt_api.h"
#include "gatt_sig_uuid.h"
#include "hid_service.h"
#include "batt_service.h"
#include "dev_info_service.h"
#include "app_config.h"
#include "sys_utils.h"
#include "driver_system.h"
#include "common_types.h"

#include "config.h"
#include "bond_store.h"
#include "v2_debug.h"

/*
 * BLE 平台后端。完整复刻原版外设行为：
 * 广播字节、32/32 间隔、MAC 派生（由 link_controller 做）、
 * bond manager 以及 GATT 服务注册。这里不保存任何状态。
 */

/*
 * 运行中的 BLE 地址 byte3 把通道编码成 BASE + channel。
 * 这与 link_controller_derive_ble_address() 一致：
 * 通道是从控制器传进来的地址里反推出来的，
 * 因此不需要任何隐藏的全局变量。
 */
#define BLE_ADDR_CHANNEL_BYTE3_BASE 0x11u
static uint8_t s_advertising_channel = 0u;
static uint8_t s_running_addr[6];

/*
 * 可通过 SWD 读的诊断量：有多少次广播请求因为协议栈没就绪被拒，
 * 以及有多少次真正发出去了。
 */
volatile uint8_t g_ble_dbg_adv_rejected;
volatile uint8_t g_ble_dbg_adv_started;
/*
 * 最后一次交给控制器的地址 + 载荷长度的快照，
 * 这样「没在空中」的报告可以和「MAC 不对」或「广播数据为空」区分开，
 * 不必重新编译。
 */
volatile uint8_t g_ble_dbg_last_addr[6];
volatile uint8_t g_ble_dbg_adv_len;
/*
 * 当前生效的名称（含后缀）和成功改名的次数。
 * 通过 SWD 读它们来确认某次 SET_BLE_NAME 到底落地没有。
 */
volatile uint8_t g_ble_dbg_name[BOND_STORE_BLE_NAME_ADV_MAX + 1u];
volatile uint8_t g_ble_dbg_name_len;
volatile uint8_t g_ble_dbg_name_updates;

/*
 * 名称的产品部分，从 NAME flash 记录里缓存而来。
 * 永不为空：记录不存在就意味着用出厂默认名。
 */
static char s_name_base[BOND_STORE_BLE_NAME_MAX + 1u];
static uint8_t s_name_base_length;

/*
 * 产品名 + "-BT<n>"。
 *
 * 只有这一个构造函数，广播载荷和 GATT Device Name 都用它 ——
 * 因为这两处以前是不一致的：广播里写着「KB-G9750-BT2」，
 * GAP 服务里却是「3Think Gaming Keyboard」，
 * 于是主控在扫描列表里看到一个名字、连上之后看到另一个。
 */
static uint8_t build_device_name(uint8_t channel, char *out)
{
    uint8_t length = 0u;
    uint8_t i;

    for (i = 0u; i < s_name_base_length; ++i) {
        out[length++] = s_name_base[i];
    }
    out[length++] = '-';
    out[length++] = 'B';
    out[length++] = 'T';
    out[length++] = (char)('1' + channel);
    out[length] = '\0';
    return length;
}

/* 把 @p channel 对应的名称推进 GAP 服务和诊断变量。 */
static void apply_device_name(uint8_t channel)
{
    char name[BOND_STORE_BLE_NAME_ADV_MAX + 1u];
    uint8_t length = build_device_name(channel, name);
    uint8_t i;

    for (i = 0u; i <= length; ++i) {
        g_ble_dbg_name[i] = (uint8_t)name[i];
    }
    g_ble_dbg_name_len = length;
    gap_dev_name_set((uint8_t *)name, length);
}

static void load_device_name(void)
{
    uint8_t length = 0u;

    if (!bond_store_load_name(s_name_base, sizeof(s_name_base), &length) || length == 0u) {
        static const char fallback[] = BOND_STORE_BLE_NAME_DEFAULT;
        length = (uint8_t)(sizeof(fallback) - 1u);
        memcpy(s_name_base, fallback, length);
    }
    s_name_base_length = length;
    RF_V2_DBG_I("[RF][BLE] name base '%s' len=%d\r\n", s_name_base, (int)length);
}

static void fill_adv_data(uint8_t channel, uint8_t *adv, uint8_t *adv_len,
                          uint8_t *scan_rsp, uint8_t *scan_rsp_len)
{
    char name[BOND_STORE_BLE_NAME_ADV_MAX + 1u];
    uint8_t name_length = build_device_name(channel, name);
    uint8_t i;
    uint8_t at = 0u;

    /* 广播数据：完整本地名 + HID UUID + 厂商数据。 */
    adv[at++] = (uint8_t)(name_length + 1u);
    adv[at++] = GAP_ADVTYPE_LOCAL_NAME_COMPLETE;
    for (i = 0u; i < name_length; ++i) {
        adv[at++] = (uint8_t)name[i];
    }
    adv[at++] = 0x03;
    adv[at++] = GAP_ADVTYPE_16BIT_COMPLETE;
    adv[at++] = LO_UINT16(HID_SERV_UUID);
    adv[at++] = HI_UINT16(HID_SERV_UUID);
    adv[at++] = 0x06;
    adv[at++] = 0xff;
    adv[at++] = 0x06; adv[at++] = 0x00; adv[at++] = 0x03; adv[at++] = 0x00; adv[at++] = 0x80;
        /*
     * 注意：原版代码在这里用 gap_get_dev_appearance() 覆写了 adv[2..3]，
     * 把名称的头两个字符改成了 0xC1 0x03（"KB" → 0xC1 0x03），
     * 名字被写坏还照样发了出去。
     * 之所以没人发现，是因为 Windows 是从扫描响应里取名字的。
     * 现在 appearance 留在它该在的地方：GAP 服务（在 app_init 里设一次），
     * 不再往名称里硬塞。
     */
    *adv_len = at;

    /* 扫描响应：同样的名称 + 发射功率。 */
    at = 0u;
    scan_rsp[at++] = (uint8_t)(name_length + 1u);
    scan_rsp[at++] = GAP_ADVTYPE_LOCAL_NAME_COMPLETE;
    for (i = 0u; i < name_length; ++i) {
        scan_rsp[at++] = (uint8_t)name[i];
    }
    scan_rsp[at++] = 0x02;
    scan_rsp[at++] = GAP_ADVTYPE_POWER_LEVEL;
    scan_rsp[at++] = 0;
    *scan_rsp_len = at;
}

static bool ble_init(void)
{
    gap_security_param_t param;
    uint16_t ble_vid;
    uint16_t ble_pid;
    char manufacturer[BOND_STORE_BLE_MANUFACTURER_MAX + 1u];
    char product[BOND_STORE_BLE_PRODUCT_MAX + 1u];
    uint8_t manufacturer_len = 0u;
    uint8_t product_len = 0u;

    gap_bond_manager_init(BLE_BONDING_INFO_SAVE_ADDR,
                          BLE_REMOTE_SERVICE_SAVE_ADDR, 4, true);
    memset(&param, 0, sizeof(param));
    param.mitm = false;
    param.ble_secure_conn = false;
    param.io_cap = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
    param.pair_init_mode = GAP_PAIRING_MODE_WAIT_FOR_REQ;
    param.bond_auth = true;
    param.password = 0;
    gap_security_param_init(&param);

        /*
     * 在第一次广播之前做，这样从第一帧起
     * GATT 名称和广播载荷就是一致的。
     */
    load_device_name();

    if (bond_store_load_ble_ids(&ble_vid, &ble_pid)) {
        dis_set_pnp_id(ble_vid, ble_pid);
    }
    if (bond_store_load_ble_identity(manufacturer, &manufacturer_len,
                                     product, &product_len)) {
        dis_set_manufacturer_name(manufacturer, manufacturer_len);
        dis_set_model_name(product, product_len);
    }
    dis_gatt_add_service();
    batt_gatt_add_service();
    hid_gatt_add_service();
    gap_local_bond_info_manager_init(BLE_LOCAL_BONDING_INFO_SAVE_ADDR, 3u, true);
    return true;
}

static bool ble_set_running_address(const uint8_t address[6])
{
    mac_addr_t mac_addr;
    memcpy(mac_addr.addr, address, 6u);
    memcpy(s_running_addr, address, 6u);
    memcpy((void *)g_ble_dbg_last_addr, mac_addr.addr, 6u);
    gap_address_set_running(&mac_addr, BLE_ADDR_TYPE_PUBLIC);
    s_advertising_channel = (address[3] >= BLE_ADDR_CHANNEL_BYTE3_BASE)
                                ? (uint8_t)(address[3] - BLE_ADDR_CHANNEL_BYTE3_BASE)
                                : 0u;
    if (s_advertising_channel >= 3u) {
        s_advertising_channel = 0u;
    }
        /*
     * GATT Device Name 也带通道后缀，而通道只有这里知道，
     * 所以只要地址（也就是通道）变了就重新应用一次。
     */
    apply_device_name(s_advertising_channel);
    return true;
}

static bool ble_bond_peer_for_running_addr(gap_mac_addr_t *peer)
{
    uint8_t peer_addr[6];
    uint8_t peer_type;

    if (!bond_store_load_ble_peer(s_running_addr, peer_addr, &peer_type)) {
        return false;
    }
    memcpy(peer->addr.addr, peer_addr, 6u);
    peer->addr_type = peer_type;
    return true;
}

static bool ble_save_peer(const uint8_t address[6], uint8_t addr_type)
{
    return bond_store_save_ble_peer(s_running_addr, address, addr_type);
}

static bool ble_start_advertising(bool is_directed, bool is_pairing, uint16_t duration)
{
    uint8_t adv_data[31];
    uint8_t scan_rsp_data[31];
    uint8_t adv_len = 0u;
    uint8_t scan_rsp_len = 0u;
    gap_adv_param_t adv_param;

    (void)is_pairing;
    (void)duration;

        /*
     * 协议栈还没准备好接受请求之前先拒绝掉。
     * gap_start_advertising() 返回 void，在 GATT 注册还在进行时会把请求丢掉；
     * 如果这里返回成功，调用方就会以为一台根本没在空中的设备正在广播 ——
     * 真机上主控干等连不上的正是这个状态。
     * GAP_EVT_ALL_SVC_ADDED 会在服务全部注册完之后重试一次。
     */
    if (!platform_services_ready()) {
        g_ble_dbg_adv_rejected++;
        return false;
    }

    memset(&adv_param, 0, sizeof(adv_param));
    if (is_directed) {
        gap_mac_addr_t peer;
        if (ble_bond_peer_for_running_addr(&peer)) {
            /* 已绑定回连：定向广播直接指向绑定主机，主机可立即响应。 */
            adv_param.adv_mode = GAP_ADV_MODE_DIRECT;
            adv_param.adv_addr_type = GAP_ADDR_TYPE_PUBLIC;
            adv_param.adv_chnl_map = GAP_ADV_CHAN_ALL;
            adv_param.adv_filt_policy = GAP_ADV_ALLOW_SCAN_ANY_CON_ANY;
            adv_param.adv_intv_min = 32;
            adv_param.adv_intv_max = 32;
            adv_param.peer_mac_addr = peer;
            gap_set_advertising_param(&adv_param);
            gap_start_advertising(0);
            g_ble_dbg_adv_len = 0u;
            g_ble_dbg_adv_started++;
            return true;
        }
    }

    fill_adv_data(s_advertising_channel, adv_data, &adv_len, scan_rsp_data, &scan_rsp_len);

    adv_param.adv_mode = GAP_ADV_MODE_UNDIRECT;
    adv_param.adv_addr_type = GAP_ADDR_TYPE_PUBLIC;
    adv_param.adv_chnl_map = GAP_ADV_CHAN_ALL;
    adv_param.adv_filt_policy = GAP_ADV_ALLOW_SCAN_ANY_CON_ANY;
    adv_param.adv_intv_min = 32;
    adv_param.adv_intv_max = 32;
    gap_set_advertising_param(&adv_param);

        /*
     * 配对和回连用的是同一份广播数据。
     * 原版回连路径传的是长度 0（「裸 MAC」），在真机上这不够：
     * Windows 会接受配对广播，却从不回应这个没有载荷的回连广播，
     * 于是切回已绑定通道后就一直在广播。
     * 用允许的最长名称（12 + 4 字节）时，广播占 31 字节里的 29 字节，
     * 扫描响应 21 字节。
     */
    gap_set_advertising_data(adv_data, adv_len);
    gap_set_advertising_rsp_data(scan_rsp_data, scan_rsp_len);
    gap_start_advertising(0);
    g_ble_dbg_adv_len = adv_len;
    g_ble_dbg_adv_started++;
    return true;
}

/*
 * 主控改过产品名。先持久化：万一 flash 写失败，
 * 广播里就保持旧名称，主控和空中的内容永远不会不一致。
 * 长度 0 表示「回到出厂默认」。
 */
static bool ble_set_device_name(const char *name, uint8_t length)
{
    char previous[BOND_STORE_BLE_NAME_MAX + 1u];
    uint8_t previous_length = s_name_base_length;
    bool need_write;

    if (length > BOND_STORE_BLE_NAME_MAX) {
        return false;
    }
    if (length > 0u && name == NULL) {
        return false;
    }
    memcpy(previous, s_name_base, sizeof(previous));

    if (length == 0u) {
        static const char fallback[] = BOND_STORE_BLE_NAME_DEFAULT;
        length = (uint8_t)(sizeof(fallback) - 1u);
        memcpy(s_name_base, fallback, length);
    } else {
        memcpy(s_name_base, name, length);
    }
    s_name_base[length] = '\0';
    s_name_base_length = length;

        /*
     * 主控把上一次开机已经发过的名称又发了一遍时，
     * 跳过这轮 flash 擦写（以及它的磨损）。
     */
    need_write = (length != previous_length) ||
                 (memcmp(previous, s_name_base, length) != 0);
    if (need_write && !bond_store_save_name(s_name_base, length)) {
        memcpy(s_name_base, previous, sizeof(previous));
        s_name_base_length = previous_length;
        RF_V2_DBG_W("[RF][BLE] name save failed, kept '%s'\r\n", s_name_base);
        return false;
    }
    g_ble_dbg_name_updates++;
    apply_device_name(s_advertising_channel);
    RF_V2_DBG_I("[RF][BLE] name set '%s' (persisted=%d)\r\n", s_name_base, (int)need_write);
    return true;
}

static bool ble_stop_advertising(void)
{
    gap_stop_advertising();
    return true;
}

static bool ble_disconnect(uint8_t conidx)
{
    gap_disconnect_req(conidx);
    return true;
}

static bool ble_send_report(uint8_t report_id, const uint8_t *data, uint16_t length)
{
    /* 这里的 report_id 是 BLE report-info 索引。 */
    if (report_id == 5u && length != 31u) { return false; }
    return hid_gatt_report_notify(app_get_context()->link.active_conidx,
                                  report_id, (uint8_t *)data, length);
}

static bool ble_delete_all_bonds(void)
{
    gap_bond_manager_delete_all();
    hid_gatt_reset_ccc();
    bond_store_clear_ble_peers();
    return true;
}

/*
 * bond manager 以对端为键，但每条记录同时也带着它创建时的本地地址。
 * 当一个通道换到新的地址代数后，绑定在已退休本地地址上的那条记录就是废的 ——
 * 它占着四个槽位之一，而且永远不可能再被匹配到。
 */
static bool ble_update_connection_params(uint8_t conidx, uint16_t interval,
                                         uint16_t latency, uint16_t timeout)
{
    gap_conn_param_update(conidx, interval, interval, latency, timeout);
    return true;
}

static bool ble_set_latency_enabled(uint8_t conidx, bool is_enabled)
{
    if (is_enabled) {
        system_latency_enable(conidx);
    } else {
        system_latency_disable(conidx);
    }
    return true;
}

static bool ble_request_mtu_exchange(uint8_t conidx)
{
    gatt_mtu_exchange_req(conidx);
    return true;
}

static bool ble_notify_battery(uint8_t percent)
{
    if (percent > 100u) {
        return false;
    }
    batt_gatt_notify(0u, percent);
    return true;
}

const link_ble_backend_t platform_ble_backend = {
    ble_init,
    ble_set_running_address,
    ble_start_advertising,
    ble_stop_advertising,
    ble_disconnect,
    ble_send_report,
    ble_delete_all_bonds,
    ble_update_connection_params,
    ble_set_latency_enabled,
    ble_request_mtu_exchange,
    ble_notify_battery,
    ble_set_device_name,
    ble_save_peer,
};
