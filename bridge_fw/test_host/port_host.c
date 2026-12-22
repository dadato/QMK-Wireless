/* bridge_port.h 的主机实现：全部用可注入的内存模型，供 PC 上验证 core/
 *
 * 固件只保留接收器（Dongle）角色：本文件不含 UART 数据面（旧 AA55 帧）与配置中继，
 * 只实现 core 仍会调用的 port_* 接口。
 */
#include "bridge_port.h"
#include "bridge_config.h"
#include "bridge_types.h"
#include "host_port.h"
#include <string.h>

/* ---------------- 时间 ---------------- */
uint32_t g_host_ms;
static uint32_t s_reset_count;
static uint32_t s_boot_count;

void host_advance_ms(uint32_t dt) { g_host_ms += dt; }
void host_time_reset(void) { g_host_ms = 0u; }

uint32_t port_millis(void) { return g_host_ms; }
void port_delay_ms(uint32_t ms) { g_host_ms += ms; }

/* ---------------- 非易失存储 ---------------- */
#define NV_BLOCKS 4
typedef struct { uint16_t id; uint16_t len; uint8_t data[64]; bool used; } nv_blk_t;
static nv_blk_t s_nv[NV_BLOCKS];
static int s_nv_fail_after = -1;

void host_nv_clear(void) { memset(s_nv, 0, sizeof(s_nv)); s_nv_fail_after = -1; }
void host_nv_fail_after(int writes) { s_nv_fail_after = writes; }

void bridge_fr2012a_command_poll(void) {}

int port_nv_read(uint16_t id, void *buf, uint16_t len)
{
    for (uint8_t i = 0u; i < NV_BLOCKS; i++) {
        if (s_nv[i].used && s_nv[i].id == id && s_nv[i].len >= len) {
            memcpy(buf, s_nv[i].data, len);
            return BRIDGE_OK;
        }
    }
    return -1;
}

int port_nv_write(uint16_t id, const void *buf, uint16_t len)
{
    if (s_nv_fail_after == 0) {
        s_nv_fail_after = -1;
        return BRIDGE_ERR_IO;
    }
    if (s_nv_fail_after > 0) {
        s_nv_fail_after--;
    }
    if (len > sizeof(s_nv[0].data)) {
        return -1;
    }
    uint8_t slot = NV_BLOCKS;
    for (uint8_t i = 0u; i < NV_BLOCKS; i++) {
        if (s_nv[i].used && s_nv[i].id == id) {
            slot = i;
            break;
        }
        if (!s_nv[i].used && slot == NV_BLOCKS) {
            slot = i;
        }
    }
    if (slot == NV_BLOCKS) {
        return -1;
    }
    s_nv[slot].id   = id;
    s_nv[slot].len  = len;
    s_nv[slot].used = true;
    memcpy(s_nv[slot].data, buf, len);
    return BRIDGE_OK;
}

/* ---------------- 射频 ---------------- */
host_radio_pkt_t g_host_radio[HOST_RADIO_MAX_PKT];
uint16_t         g_host_radio_count;
static bool      s_radio_conn[3];
static bool      s_radio_up[3];
static bool      s_radio_fail_next;
static uint8_t   s_test_channel;

void host_radio_reset(void)
{
    /* 只清空抓包缓冲与故障注入，**不得**清连接状态：
     * 连接状态由 core 的模式事务驱动，测试里被清掉会与 core 视图不一致 */
    g_host_radio_count = 0u;
    s_radio_fail_next  = false;
}

void host_radio_clear_links(void)
{
    memset(s_radio_conn, 0, sizeof(s_radio_conn));
    memset(s_radio_up, 0, sizeof(s_radio_up));
}

void host_radio_set_connected(uint8_t mode, bool connected)
{
    if (mode < 3u) {
        s_radio_conn[mode] = connected;
    }
}

void host_radio_fail_next(bool fail) { s_radio_fail_next = fail; }

host_radio_pkt_t *host_radio_last(void)
{
    return (g_host_radio_count > 0u) ? &g_host_radio[g_host_radio_count - 1u] : 0;
}

int port_radio_init(uint8_t mode)
{
    if (mode > BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    s_radio_up[mode] = true;
    return BRIDGE_OK;
}

int port_radio_deinit(uint8_t mode)
{
    if (mode > BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    s_radio_up[mode]   = false;
    s_radio_conn[mode] = false;
    return BRIDGE_OK;
}

int port_radio_send(uint8_t mode, const uint8_t *payload, uint8_t len)
{
    if (mode > BRIDGE_RADIO_2G4 || !s_radio_up[mode]) {
        return BRIDGE_ERR_STATE;
    }
    if (s_radio_fail_next) {
        s_radio_fail_next = false;
        return BRIDGE_ERR_IO;
    }
    if (g_host_radio_count < HOST_RADIO_MAX_PKT) {
        host_radio_pkt_t *p = &g_host_radio[g_host_radio_count++];
        p->mode = mode;
        p->len  = (len > HOST_RADIO_PAYLOAD) ? HOST_RADIO_PAYLOAD : len;
        memset(p->data, 0, sizeof(p->data));
        memcpy(p->data, payload, p->len);
    }
    return BRIDGE_OK;
}

bool port_radio_is_connected(uint8_t mode)
{
    return (mode < 3u) && s_radio_conn[mode];
}

uint8_t port_radio_protocol_ver(uint8_t mode) { (void)mode; return 1u; }

static uint32_t s_pair_start_cnt[3];  /* 下标 = BRIDGE_RADIO_*（0/1/2） */

int port_radio_pair_start(uint8_t mode)
{
    if (mode < 3u) {
        s_pair_start_cnt[mode]++;
    }
    return BRIDGE_OK;
}

static uint32_t s_pair_stop_cnt[3];   /* 下标 = BRIDGE_RADIO_*（0/1/2） */

int port_radio_pair_stop(uint8_t mode)
{
    if (mode < 3u) {
        s_pair_stop_cnt[mode]++;
    }
    return BRIDGE_OK;
}

int port_radio_adv_resume(uint8_t mode)
{
    (void)mode;
    return BRIDGE_OK;
}

uint32_t host_radio_pair_start_count(uint8_t mode)
{
    return (mode < 3u) ? s_pair_start_cnt[mode] : 0u;
}

void host_radio_pair_start_reset(void)
{
    s_pair_start_cnt[0] = 0u;
    s_pair_start_cnt[1] = 0u;
    s_pair_start_cnt[2] = 0u;
}

uint32_t host_radio_pair_stop_count(uint8_t mode)
{
    return (mode < 3u) ? s_pair_stop_cnt[mode] : 0u;
}

void host_radio_pair_stop_reset(void)
{
    s_pair_stop_cnt[0] = 0u;
    s_pair_stop_cnt[1] = 0u;
    s_pair_stop_cnt[2] = 0u;
}

int port_radio_connect_profile(uint8_t mode, uint8_t profile)
{
    (void)profile;
    if (mode < 3u) {
        s_radio_conn[mode] = true;
    }
    return BRIDGE_OK;
}

static uint32_t s_unpair_cnt[3];   /* 下标 = BRIDGE_RADIO_*（0/1/2） */

int port_radio_unpair(uint8_t mode, uint8_t profile)
{
    if (mode < 3u) {
        s_unpair_cnt[mode]++;
    }
    (void)profile;
    return BRIDGE_OK;
}

uint32_t host_radio_unpair_count(uint8_t mode)
{
    return (mode < 3u) ? s_unpair_cnt[mode] : 0u;
}

void host_radio_unpair_reset(void)
{
    s_unpair_cnt[0] = 0u;
    s_unpair_cnt[1] = 0u;
    s_unpair_cnt[2] = 0u;
}

int port_radio_set_report_period_ms(uint8_t mode, uint16_t ms)
{
    (void)mode; (void)ms;
    return BRIDGE_OK;
}

/* 建链取证快照：主机侧桩返回全 0（诊断仅用于真机取证）。
 * 长度须与真机一致 = 42B（24B 基础 + 18B 接收腿取证），否则 core 侧按 42B 布局
 * 转发时字段会错位。 */
int port_radio_diag(uint8_t *out, uint8_t *out_len)
{
    if (out == 0 || out_len == 0) {
        return BRIDGE_ERR_PARAM;
    }
    memset(out, 0, 42u);
    *out_len = 42u;
    return BRIDGE_OK;
}

/* BLE HID 服务注册取证：Dongle 无 BLE HID 角色，主机侧桩返回"未调用(0xFF) + 句柄全 0" */
int port_hid_diag(uint8_t *out, uint8_t *out_len)
{
    if (out == 0 || out_len == 0) {
        return BRIDGE_ERR_PARAM;
    }
    memset(out, 0, 12u);
    out[0] = 0xFFu;
    *out_len = 12u;
    return BRIDGE_OK;
}

/* ---------------- HID 全键释放 ----------------
 * 目标侧（Dongle）把各报表类型的全 0 帧推给 USB 主机；主机侧只记调用次数，
 * 供 core 断言「断链 / 切模式 / USB 复位等路径都做了防卡键释放」。 */
static uint32_t s_hid_release_cnt;

void port_hid_release_all(void) { s_hid_release_cnt++; }

uint32_t host_hid_release_count(void) { return s_hid_release_cnt; }
void     host_hid_release_reset(void) { s_hid_release_cnt = 0u; }

/* ---------------- 透传通道 ---------------- */
uint8_t  g_host_tunnel[HOST_TUNNEL_BUF];
uint16_t g_host_tunnel_len;
uint8_t  g_host_tunnel_kind;

void host_tunnel_reset(void)
{
    g_host_tunnel_len  = 0u;
    g_host_tunnel_kind = 0u;
}

int port_tunnel_send(uint8_t kind, const uint8_t *payload, uint8_t len)
{
    if (payload == 0 || len == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    g_host_tunnel_kind = kind;
    g_host_tunnel_len  = (len > HOST_TUNNEL_BUF) ? HOST_TUNNEL_BUF : len;
    memset(g_host_tunnel, 0, sizeof(g_host_tunnel));
    memcpy(g_host_tunnel, payload, g_host_tunnel_len);
    return BRIDGE_OK;
}

/* ---------------- 名称 / USB 标识 ----------------
 * 主机模型按接收器角色复刻目标侧 bridge_radio_ch58x.c 的支持矩阵：
 *   Dongle：USB 名 / VID-PID 本地生效，BLE 名返回 UNSUPPORTED */
#define HOST_NAME_BUF 32u
static uint8_t  s_name_buf[HOST_NAME_BUF];
static uint8_t  s_name_len;
static int      s_name_target = -1;
static int      s_usb_vid = -1;
static int      s_usb_pid = -1;

void host_name_reset(void)
{
    s_name_len    = 0u;
    s_name_target = -1;
    s_usb_vid     = -1;
    s_usb_pid     = -1;
}

int host_name_target(void) { return s_name_target; }

const uint8_t *host_name(uint8_t *len)
{
    if (s_name_target < 0) {
        if (len != 0) { *len = 0u; }
        return 0;
    }
    if (len != 0) { *len = s_name_len; }
    return s_name_buf;
}

int host_usb_vid(void)        { return s_usb_vid; }
int host_usb_pid(void)        { return s_usb_pid; }

bool port_is_dongle(void) { return true; }

int port_set_name(uint8_t target, const uint8_t *name, uint8_t len)
{
    uint8_t n = 0u;

    if (name == 0 || len == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    if (target != BRIDGE_NAME_TARGET_USB &&
        target != BRIDGE_NAME_TARGET_USB_MANUFACTURER) {
        return BRIDGE_ERR_UNSUPPORTED;      /* 接收器无 BLE 广播名 */
    }
    while ((n < len) && (n < HOST_NAME_BUF)) {
        s_name_buf[n] = name[n];
        n++;
    }
    s_name_len    = n;
    s_name_target = (int)target;
    return BRIDGE_OK;
}

int port_set_usb_ids(uint16_t vid, uint16_t pid)
{
    s_usb_vid = (int)vid;
    s_usb_pid = (int)pid;
    return BRIDGE_OK;
}

/* ---------------- 芯片 / SRRC ---------------- */
int port_chip_get_mac(uint8_t mac[6])
{
    static const uint8_t k_mac[6] = { 0x11u, 0x22u, 0x33u, 0x44u, 0xABu, 0xCDu };
    memcpy(mac, k_mac, 6u);
    return BRIDGE_OK;
}

int port_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power)
{
    (void)mode; (void)power;
    s_test_channel = channel;
    return BRIDGE_OK;
}

/* ---------------- 日志 ---------------- */
uint16_t g_host_log_lines;
static char s_logbuf[65536];
static uint32_t s_logbuf_len;

void host_log_reset(void) { g_host_log_lines = 0u; s_logbuf_len = 0u; }

void port_log_write(const char *s, uint16_t len)
{
    for (uint16_t i = 0u; i < len; i++) {
        if (s_logbuf_len + 1u < sizeof(s_logbuf)) {
            s_logbuf[s_logbuf_len++] = s[i];
        }
        if (s[i] == '\n') {
            g_host_log_lines++;
        }
    }
    if (s_logbuf_len < sizeof(s_logbuf)) {
        s_logbuf[s_logbuf_len] = '\0';
    }
}

/* ---------------- GPIO ---------------- */
static bool     s_vbus;
static bool     s_link;

void host_set_vbus(bool present) { s_vbus = present; }
uint32_t host_reset_count(void) { return s_reset_count; }
uint32_t host_bootloader_count(void) { return s_boot_count; }

void port_gpio_init(void) { }
void port_gpio_set_wake(bool active) { (void)active; }   /* Dongle 无 WAKE 线 */
void port_gpio_set_link(bool connected) { s_link = connected; (void)s_link; }

bool     port_vbus_present(void) { return s_vbus; }

/* ---------------- 系统 ---------------- */
void port_enter_bootloader(void) { s_boot_count++; }
void port_reset(void) { s_reset_count++; }
void port_on_leds(uint8_t led_state) { (void)led_state; }

/* ---------------- 固件升级（port_fw_* 抓包） ---------------- */
#define HOST_FW_BUF  1024u

static bool     s_fw_active;
static uint32_t s_fw_total;
static uint32_t s_fw_written;
static uint32_t s_fw_crc;
static uint32_t s_fw_finish_cnt;
static uint32_t s_fw_abort_cnt;
static uint8_t  s_fw_buf[HOST_FW_BUF];
static uint32_t s_fw_buf_len;

void host_fw_reset(void)
{
    s_fw_active = false;
    s_fw_total = 0u;
    s_fw_written = 0u;
    s_fw_crc = 0u;
    s_fw_finish_cnt = 0u;
    s_fw_abort_cnt = 0u;
    s_fw_buf_len = 0u;
}

uint32_t host_fw_total(void) { return s_fw_total; }
uint32_t host_fw_written(void) { return s_fw_written; }
uint32_t host_fw_finish_crc(void) { return s_fw_crc; }
uint32_t host_fw_finish_count(void) { return s_fw_finish_cnt; }
uint32_t host_fw_abort_count(void) { return s_fw_abort_cnt; }

const uint8_t *host_fw_data(uint32_t *len)
{
    if (len) {
        *len = s_fw_buf_len;
    }
    return s_fw_buf;
}

int port_fw_begin(uint32_t total_len)
{
    if (total_len == 0u || total_len > BRIDGE_FW_MAX_LEN) {
        return BRIDGE_ERR_PARAM;
    }
    s_fw_active = true;
    s_fw_total = total_len;
    s_fw_written = 0u;
    s_fw_buf_len = 0u;
    return BRIDGE_OK;
}

int port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len)
{
    if (!s_fw_active) {
        return BRIDGE_ERR_STATE;
    }
    if (offset != s_fw_written || offset + len > s_fw_total) {
        return BRIDGE_ERR_PARAM;
    }
    if (d == 0 || len == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    if (s_fw_buf_len + len <= HOST_FW_BUF) {
        memcpy(&s_fw_buf[s_fw_buf_len], d, len);
        s_fw_buf_len += len;
    }
    s_fw_written += len;
    return BRIDGE_OK;
}

void port_fw_finish(uint32_t crc)
{
    s_fw_crc = crc;
    s_fw_finish_cnt++;
    s_fw_active = false;        /* 目标侧此处复位不复返；主机侧返回以便断言 */
}

void port_fw_abort(void)
{
    s_fw_abort_cnt++;
    s_fw_active = false;
}
