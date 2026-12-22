/* 主机端功能验证（一）：core/ —— 接收器（Dongle）角色
 *
 * 固件只保留接收器：没有 SK32、没有 UART 命令入口，故本套用例只覆盖接收器仍存在的
 * 控制流：
 *   上电缺省模式 / VBUS 仲裁 / 射频链路状态驱动 / 断链与切模式的全键释放
 *   / 配对窗口超时回落 / 2.4G 绑定与配置掉电保持 / SRRC 定频门 /
 *   上电下发 NV 名称与 USB 标识 / 固件升级状态机。
 *
 * 编译运行见 test_host/Makefile 的 `make test-core`（port_host.c 顶替整个 port 层）。
 */
#include <stdio.h>
#include <string.h>

#include "bridge_app.h"
#include "bridge_cfg.h"
#include "bridge_config.h"
#include "bridge_crc32.h"
#include "bridge_hid.h"
#include "bridge_mode.h"
#include "bridge_ota.h"
#include "bridge_port.h"
#include "bridge_power.h"
#include "bridge_rf24pair.h"
#include "bridge_test.h"
#include "bridge_types.h"
#include "host_port.h"

/* ---------------- 迷你测试框架 ---------------- */
static int s_pass;
static int s_fail;
static const char *s_case;

#define CASE(name) do { s_case = (name); } while (0)

#define CHECK(cond) do {                                                        \
    if (cond) { s_pass++; } else {                                              \
        s_fail++;                                                               \
        printf("  FAIL %s:%d  [%s]  %s\n", __FILE__, __LINE__, s_case, #cond);   \
    }                                                                           \
} while (0)

#define CHECK_EQ(a, b) do {                                                     \
    long _a = (long)(a), _b = (long)(b);                                        \
    if (_a == _b) { s_pass++; } else {                                          \
        s_fail++;                                                               \
        printf("  FAIL %s:%d  [%s]  %s=%ld expected %ld\n",                     \
               __FILE__, __LINE__, s_case, #a, _a, _b);                          \
    }                                                                           \
} while (0)

#define CHECK_STR(a, b) CHECK(strcmp((a), (b)) == 0)

/* ---------------- 公共工具 ---------------- */

/* 干净基线：清 NV / 抓包 / 时间，再完整跑一遍上电初始化 */
static void reset_all(void)
{
    host_nv_clear();
    host_radio_clear_links();
    host_radio_reset();
    host_name_reset();
    host_fw_reset();
    host_tunnel_reset();
    host_hid_release_reset();
    host_log_reset();
    host_time_reset();
    host_set_vbus(false);

    host_log_reset();
    bridge_app_init();

    host_radio_reset();
}

/* 模拟"厂商射频链路已连接/断开"并投递到 core 模式状态机 */
static void connect_radio(uint8_t radio)
{
    host_radio_set_connected(radio, true);
    bridge_mode_on_radio_event(BRIDGE_RADIO_EVT_CONNECTED);
}

static void disconnect_radio(uint8_t radio)
{
    host_radio_set_connected(radio, false);
    bridge_mode_on_radio_event(BRIDGE_RADIO_EVT_DISCONNECTED);
}

/* ---------------- 用例 ---------------- */

static void test_app_init(void)
{
    CASE("上电初始化：接收器缺省 2.4G 接收");

    reset_all();

    CHECK_EQ(bridge_cfg_get()->usb_vid, 0x3A27u);
    CHECK_EQ(bridge_cfg_get()->usb_pid, 0xFFC1u);
    CHECK_STR(bridge_cfg_usb_name(), "SK32 Wireless");
    CHECK_STR(bridge_cfg_usb_manufacturer(), "3Thihk");
    CHECK_EQ(bridge_cfg_usb_manufacturer_len(), 6u);
    CHECK_EQ(bridge_mode_default(), MODE_2G4);
    CHECK_EQ(bridge_mode_get(), MODE_2G4);
    CHECK(bridge_mode_is_wireless());
    CHECK(!bridge_mode_is_connected());
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_NONE);   /* 未连接不转发 */
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_DISCONN);
    CHECK(!bridge_mode_vbus_present());
    CHECK(g_host_log_lines > 0u);                          /* 上电日志已落 port */
}

static void test_mode_names(void)
{
    CASE("模式名表");

    CHECK_STR(bridge_mode_name(MODE_USB), "USB");
    CHECK_STR(bridge_mode_name(MODE_BLE), "BLE");
    CHECK_STR(bridge_mode_name(MODE_BLE_PAIR), "BLE_PAIR");
    CHECK_STR(bridge_mode_name(MODE_2G4), "2G4");
    CHECK_STR(bridge_mode_name(MODE_2G4_PAIR), "2G4_PAIR");
    CHECK_STR(bridge_mode_name(MODE_OTA), "OTA");
    CHECK_STR(bridge_mode_name(MODE_SLEEP), "SLEEP");
    CHECK_STR(bridge_mode_name((bridge_mode_t)99), "?");
}

static void test_vbus_priority(void)
{
    CASE("VBUS 插入强制 USB / 拔出恢复记忆无线模式");

    reset_all();

    /* 记忆一个过渡态（配对窗口）：拔出后**不得**恢复到 *_PAIR */
    CHECK_EQ(bridge_mode_request(MODE_2G4_PAIR, true), BRIDGE_OK);
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);

    /* 插入 VBUS：直采兜底（bridge_mode_poll）驱动 -> USB，射频全关 */
    host_set_vbus(true);
    bridge_app_poll();
    CHECK_EQ(bridge_mode_get(), MODE_USB);
    CHECK(bridge_mode_vbus_present());
    CHECK(!bridge_mode_is_wireless());
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_NONE);
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_USB);

    /* VBUS 在场时拒绝一切无线模式 */
    CHECK_EQ(bridge_mode_request(MODE_2G4, false), BRIDGE_ERR_VBUS);

    /* 拔出：回到记忆模式（2G4_PAIR -> 2G4） */
    host_set_vbus(false);
    bridge_app_poll();
    CHECK(!bridge_mode_vbus_present());
    CHECK_EQ(bridge_mode_get(), MODE_2G4);
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_NONE);   /* 尚未连接 */

    /* 非法模式码 */
    CHECK_EQ(bridge_mode_request(0x7Fu, false), BRIDGE_ERR_PARAM);
}

static void test_radio_link(void)
{
    CASE("射频连接/断开驱动链路状态，切模式前释放按键");

    reset_all();
    connect_radio(BRIDGE_RADIO_2G4);
    CHECK(bridge_mode_is_connected());
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_2G4);
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_LINKED);

    /* 按住键时切模式：事务第一步必须 release_all（防卡键） */
    host_hid_release_reset();
    CHECK_EQ(bridge_mode_request(MODE_2G4_PAIR, true), BRIDGE_OK);
    CHECK_EQ(host_hid_release_count(), 1u);
    CHECK(!bridge_mode_is_connected());          /* 重新初始化后未连接 */

    /* 配对窗口内连接成功：自动脱离窗口并落到 2G4 常规模式 */
    connect_radio(BRIDGE_RADIO_2G4);
    CHECK_EQ(bridge_mode_get(), MODE_2G4);
    CHECK(bridge_mode_is_connected());

    /* 断开：链路状态清除（掉线本身即触发全键释放） */
    host_hid_release_reset();
    disconnect_radio(BRIDGE_RADIO_2G4);
    CHECK_EQ(host_hid_release_count(), 1u);
    CHECK(!bridge_mode_is_connected());
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_DISCONN);

    /* 未定义事件不得改变状态，也不得触发释放 */
    host_hid_release_reset();
    bridge_mode_on_radio_event(0x7Fu);
    CHECK(!bridge_mode_is_connected());
    CHECK_EQ(host_hid_release_count(), 0u);
}

static void test_hid_release_all(void)
{
    CASE("全键释放：core 转发到 port_hid_release_all 并返回 OK");

    reset_all();
    connect_radio(BRIDGE_RADIO_2G4);

    host_hid_release_reset();
    CHECK_EQ(bridge_hid_release_all(), BRIDGE_OK);
    CHECK_EQ(host_hid_release_count(), 1u);

    /* 幂等：可重复调用，每次都会推一帧全 0（重复推零报无害） */
    CHECK_EQ(bridge_hid_release_all(), BRIDGE_OK);
    CHECK_EQ(host_hid_release_count(), 2u);
}

static void test_link_loss_release(void)
{
    CASE("链路静默断链（DISCONNECTED）→ 全键释放");

    reset_all();
    connect_radio(BRIDGE_RADIO_2G4);
    CHECK(bridge_mode_is_connected());

    /* 正常连接态：无释放动作 */
    host_hid_release_reset();
    CHECK_EQ(host_hid_release_count(), 0u);

    /* port 层 3s 静默判定后上报 DISCONNECTED：core 必须先松开所有键 */
    disconnect_radio(BRIDGE_RADIO_2G4);
    CHECK_EQ(host_hid_release_count(), 1u);
    CHECK(!bridge_mode_is_connected());
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_DISCONN);

    /* 重复上报（重连前多次静默）：仍释放，且不改变模式 */
    host_hid_release_reset();
    bridge_mode_on_radio_event(BRIDGE_RADIO_EVT_DISCONNECTED);
    CHECK_EQ(host_hid_release_count(), 1u);
    CHECK_EQ(bridge_mode_get(), MODE_2G4);

    /* 重连后按键正常：链路恢复，等待下一次释放 */
    host_hid_release_reset();
    connect_radio(BRIDGE_RADIO_2G4);
    CHECK(bridge_mode_is_connected());
    CHECK_EQ(host_hid_release_count(), 0u);
}

static void test_pair_timeout(void)
{
    CASE("配对窗口超时回落 2.4G");

    reset_all();
    host_radio_pair_start_reset();
    host_radio_pair_stop_reset();
    bridge_mode_set_pair_timeout(2u);                  /* 不落盘，仅 RAM */

    CHECK_EQ(bridge_mode_request(MODE_2G4_PAIR, true), BRIDGE_OK);
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_PAIRING);
    CHECK_EQ(host_radio_pair_start_count(BRIDGE_RADIO_2G4), 1u);
    CHECK(bridge_mode_is_wireless());
    CHECK(!bridge_mode_is_connected());

    host_advance_ms(1000u);
    bridge_app_poll();
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);         /* 未到期不得回落 */

    host_advance_ms(1100u);
    bridge_app_poll();
    CHECK_EQ(bridge_mode_get(), MODE_2G4);
    CHECK_EQ(host_radio_pair_stop_count(BRIDGE_RADIO_2G4), 1u);
    CHECK_EQ(bridge_mode_wireless_state(), BRIDGE_WL_2G4_DISCONN);

    bridge_mode_set_pair_timeout(BRIDGE_PAIR_TIMEOUT_S);
}

static void test_rf24pair_persist(void)
{
    const uint8_t key[4]  = { 0x0Au, 0x1Bu, 0x2Cu, 0x3Du };
    const uint8_t peer[4] = { 0x33u, 0x44u, 0xABu, 0xCDu };
    const uint8_t rnd[4]  = { 0x01u, 0x02u, 0x03u, 0x04u };
    uint16_t link;

    CASE("2.4G 绑定记录掉电保持 / 解绑清除");

    reset_all();
    bridge_rf24pair_forget();
    CHECK(!bridge_rf24pair_is_bound());
    CHECK_EQ(bridge_rf24pair_link_id(), 0u);

    bridge_rf24pair_store(key, peer, rnd);
    CHECK(bridge_rf24pair_is_bound());
    link = bridge_rf24pair_link_id();
    CHECK(link != 0u);

    /* 模拟掉电重启：绑定记录仍在 NV 中 */
    host_radio_clear_links();
    bridge_app_init();
    CHECK(bridge_rf24pair_is_bound());
    CHECK_EQ(bridge_rf24pair_link_id(), link);
    CHECK(memcmp(bridge_rf24pair_get()->peer_id, peer, 4u) == 0);

    /* 解绑后重载仍为未绑定 */
    bridge_rf24pair_forget();
    bridge_app_init();
    CHECK(!bridge_rf24pair_is_bound());
    CHECK_EQ(bridge_rf24pair_link_id(), 0u);
}

static void test_cfg_persist(void)
{
    uint8_t policy = BRIDGE_SLEEP_POLICY_MANUAL;

    CASE("配置持久化：睡眠策略与标志跨重 init 保持");

    reset_all();
    CHECK_EQ(bridge_cfg_get()->sleep_policy, BRIDGE_SLEEP_POLICY_MANUAL);  /* 出厂默认 */
    CHECK_EQ(bridge_cfg_get()->rf24_report_ms, 1u);                        /* 1ms（D5） */

    CHECK_EQ(bridge_cfg_set_sleep_policy(BRIDGE_SLEEP_POLICY_AUTO), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_sleep_times(5u, 9u), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_adv_name_mac(0u), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_rf24_report_ms(4u), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_sleep_policy(9u), BRIDGE_ERR_PARAM);           /* 越界 */

    bridge_app_init();
    CHECK_EQ(bridge_cfg_get()->sleep_policy, BRIDGE_SLEEP_POLICY_AUTO);
    CHECK_EQ(bridge_cfg_get()->sleep_idle_s, 5u);
    CHECK_EQ(bridge_cfg_get()->sleep_deep_s, 9u);
    CHECK_EQ(bridge_cfg_get()->adv_name_with_mac, 0u);
    CHECK_EQ(bridge_cfg_get()->rf24_report_ms, 4u);

    /* SET_CONFIG 统一入口：key 0x06 = 睡眠策略 */
    CHECK_EQ(bridge_cfg_apply(BRIDGE_CFG_KEY_SLEEP_POLICY, &policy, 1u), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_get()->sleep_policy, BRIDGE_SLEEP_POLICY_MANUAL);
    CHECK_EQ(bridge_cfg_apply(BRIDGE_CFG_KEY_REPORT_PERIOD, &policy, 2u),
             BRIDGE_ERR_PARAM);                                             /* 长度不符 */
}

static void test_power_external(void)
{
    CASE("电量/充电状态只由外部输入");

    reset_all();
    CHECK_EQ(bridge_power_battery_percent(), 0u);
    CHECK(!bridge_power_charger_active());
    CHECK(!bridge_power_has_external());

    bridge_power_set_external(63u, true);
    CHECK_EQ(bridge_power_battery_percent(), 63u);
    CHECK(bridge_power_charger_active());
    CHECK(bridge_power_has_external());

    bridge_power_set_external(150u, false);          /* >100 截断 */
    CHECK_EQ(bridge_power_battery_percent(), 100u);
    CHECK(!bridge_power_charger_active());

    /* 重新初始化后外部输入失效（需上位机重新下发） */
    bridge_app_init();
    CHECK(!bridge_power_has_external());
    CHECK_EQ(bridge_power_battery_percent(), 0u);
}

static void test_srrc_test_mode(void)
{
    CASE("SRRC 定频：进入/退出 + 定频期间不转发");

    reset_all();
    connect_radio(BRIDGE_RADIO_2G4);
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_2G4);

    /* 进入定频前先全键释放（防卡键），之后射频不参与业务转发 */
    host_hid_release_reset();
    CHECK_EQ(bridge_test_set_mode(1u, 19u, 2u), BRIDGE_OK);
    CHECK_EQ(host_hid_release_count(), 1u);
    CHECK(bridge_test_is_active());
    CHECK_EQ(bridge_test_channel(), 19u);
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_NONE);

    /* 参数边界 */
    CHECK_EQ(bridge_test_set_mode(2u, 0u, 0u), BRIDGE_ERR_PARAM);
    CHECK_EQ(bridge_test_set_mode(1u, (uint8_t)(BRIDGE_TEST_CH_MAX + 1u), 0u),
             BRIDGE_ERR_PARAM);
    CHECK_EQ(bridge_test_set_mode(1u, 0u, (uint8_t)(BRIDGE_TEST_POWER_MAX + 1u)),
             BRIDGE_ERR_PARAM);

    /* 退出：转发恢复 */
    CHECK_EQ(bridge_test_set_mode(0u, 0u, 0u), BRIDGE_OK);
    CHECK(!bridge_test_is_active());
    CHECK_EQ(bridge_mode_radio_id(), BRIDGE_RADIO_2G4);
}

static void test_apply_ident(void)
{
    const char *nm = "DGL-TEST";
    const uint8_t *name;
    uint8_t len = 0u;

    CASE("上电下发 NV 名称 / USB 标识");

    reset_all();
    /* 默认值不下发（避免每次上电多一次 USB 重枚举） */
    CHECK_EQ(host_name_target(), -1);
    CHECK_EQ(host_usb_vid(), -1);

    CHECK_EQ(bridge_cfg_set_name(BRIDGE_NAME_TARGET_USB, (const uint8_t *)nm,
                                 (uint8_t)strlen(nm)), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_usb_ids(0x1234u, 0x5678u), BRIDGE_OK);

    host_name_reset();
    bridge_app_init();
    CHECK_EQ(host_name_target(), BRIDGE_NAME_TARGET_USB);
    name = host_name(&len);
    CHECK(name != 0);
    CHECK_EQ(len, 8u);
    CHECK(memcmp(name, nm, 8u) == 0);
    CHECK_EQ(host_usb_vid(), 0x1234);
    CHECK_EQ(host_usb_pid(), 0x5678);

    CASE("USB 配置写失败恢复 RAM / 重试持久化");
    for (int fail_after = 0; fail_after <= 1; fail_after++) {
        host_nv_fail_after(fail_after);
        CHECK_EQ(bridge_cfg_set_name(BRIDGE_NAME_TARGET_USB,
                                     (const uint8_t *)"RETRY", 5u), BRIDGE_ERR_IO);
        CHECK_STR(bridge_cfg_usb_name(), nm);
        CHECK_EQ(bridge_cfg_usb_name_len(), 8u);
        bridge_cfg_init();
        CHECK_STR(bridge_cfg_usb_name(), nm);
        CHECK_EQ(bridge_cfg_usb_name_len(), 8u);
        CHECK_EQ(bridge_cfg_get()->usb_vid, 0x1234u);
        CHECK_EQ(bridge_cfg_get()->usb_pid, 0x5678u);
    }
    host_nv_fail_after(0);
    CHECK_EQ(bridge_cfg_set_usb_ids(0xABCDu, 0xEF01u), BRIDGE_ERR_IO);
    CHECK_EQ(bridge_cfg_get()->usb_vid, 0x1234u);
    CHECK_EQ(bridge_cfg_get()->usb_pid, 0x5678u);
    bridge_cfg_init();
    CHECK_STR(bridge_cfg_usb_name(), nm);
    CHECK_EQ(bridge_cfg_get()->usb_vid, 0x1234u);
    CHECK_EQ(bridge_cfg_get()->usb_pid, 0x5678u);

    CHECK_EQ(bridge_cfg_set_name(BRIDGE_NAME_TARGET_USB,
                                 (const uint8_t *)"RETRY", 5u), BRIDGE_OK);
    CHECK_EQ(bridge_cfg_set_usb_ids(0xABCDu, 0xEF01u), BRIDGE_OK);
    bridge_app_init();
    CHECK_STR(bridge_cfg_usb_name(), "RETRY");
    CHECK_EQ(bridge_cfg_usb_name_len(), 5u);
    CHECK_EQ(host_usb_vid(), 0xABCD);
    CHECK_EQ(host_usb_pid(), 0xEF01);

    CASE("USB 厂商名持久化 / 上电下发 / 写失败回滚");
    CHECK_STR(bridge_cfg_usb_manufacturer(), "3Thihk");
    CHECK_EQ(bridge_cfg_set_usb_manufacturer((const uint8_t *)"ACME", 4u), BRIDGE_OK);
    CHECK_STR(bridge_cfg_usb_manufacturer(), "ACME");
    CHECK_EQ(bridge_cfg_usb_manufacturer_len(), 4u);
    bridge_cfg_init();
    CHECK_STR(bridge_cfg_usb_manufacturer(), "ACME");
    CHECK_EQ(bridge_cfg_usb_manufacturer_len(), 4u);

    host_name_reset();
    bridge_app_init();
    CHECK_EQ(host_name_target(), BRIDGE_NAME_TARGET_USB_MANUFACTURER);
    name = host_name(&len);
    CHECK(name != 0);
    CHECK_EQ(len, 4u);
    CHECK(memcmp(name, "ACME", 4u) == 0);

    host_nv_fail_after(0);
    CHECK_EQ(bridge_cfg_set_usb_manufacturer((const uint8_t *)"NEWMFG", 6u), BRIDGE_ERR_IO);
    CHECK_STR(bridge_cfg_usb_manufacturer(), "ACME");
    CHECK_EQ(bridge_cfg_usb_manufacturer_len(), 4u);
    bridge_cfg_init();
    CHECK_STR(bridge_cfg_usb_manufacturer(), "ACME");
    CHECK_EQ(bridge_cfg_set_usb_manufacturer((const uint8_t *)"", 0u), BRIDGE_ERR_PARAM);
    CHECK_EQ(bridge_cfg_set_usb_manufacturer((const uint8_t *)"1234567890123456789012", 22u), BRIDGE_ERR_PARAM);
}

static void test_ota_state_machine(void)
{
    uint8_t  img[16];
    uint8_t  begin[8];
    uint8_t  chunk[4u + 8u];
    uint32_t crc;
    uint8_t  i;

    CASE("固件升级状态机（USB HID 收包 → port_fw_*）");

    reset_all();
    for (i = 0u; i < 16u; i++) {
        img[i] = (uint8_t)(0x30u + i);
    }
    crc = bridge_crc32(img, 16u);

    /* 未开始：数据帧拒绝 */
    memset(chunk, 0, sizeof(chunk));
    CHECK_EQ(bridge_ota_data(chunk, (uint8_t)sizeof(chunk)), BRIDGE_ERR_STATE);
    CHECK(!bridge_ota_active());

    begin[0] = 16u; begin[1] = 0u; begin[2] = 0u; begin[3] = 0u;
    begin[4] = (uint8_t)(crc & 0xFFu);
    begin[5] = (uint8_t)((crc >> 8) & 0xFFu);
    begin[6] = (uint8_t)((crc >> 16) & 0xFFu);
    begin[7] = (uint8_t)((crc >> 24) & 0xFFu);
    CHECK_EQ(bridge_ota_begin(begin, 3u), BRIDGE_ERR_PARAM);     /* 长度不符 */
    CHECK_EQ(bridge_ota_begin(begin, (uint8_t)sizeof(begin)), BRIDGE_OK);
    CHECK(bridge_ota_active());
    CHECK_EQ(host_fw_total(), 16u);

    /* 乱序（offset != 已写入量）拒绝 */
    chunk[0] = 4u;
    memcpy(&chunk[4], img, 8u);
    CHECK_EQ(bridge_ota_data(chunk, (uint8_t)sizeof(chunk)), BRIDGE_ERR_PARAM);

    chunk[0] = 0u;
    memcpy(&chunk[4], img, 8u);
    CHECK_EQ(bridge_ota_data(chunk, (uint8_t)sizeof(chunk)), BRIDGE_OK);
    chunk[0] = 8u;
    memcpy(&chunk[4], &img[8], 8u);
    CHECK_EQ(bridge_ota_data(chunk, (uint8_t)sizeof(chunk)), BRIDGE_OK);
    CHECK_EQ(host_fw_written(), 16u);

    /* 结束校验：长度参数错 -> PARAM；CRC 相符 -> OK */
    CHECK_EQ(bridge_ota_end(0, 1u), BRIDGE_ERR_PARAM);
    CHECK_EQ(bridge_ota_end(0, 0u), BRIDGE_OK);
    bridge_ota_apply();
    CHECK_EQ(host_fw_finish_count(), 1u);
    CHECK_EQ(host_fw_finish_crc(), crc);

    /* 放弃路径 */
    CHECK_EQ(bridge_ota_begin(begin, (uint8_t)sizeof(begin)), BRIDGE_OK);
    bridge_ota_abort();
    CHECK(!bridge_ota_active());
    CHECK_EQ(host_fw_abort_count(), 1u);
}

int main(void)
{
    printf("=== CH582F bridge core test (board=%s, role=dongle) ===\n",
           BRIDGE_BOARD_NAME);

    test_app_init();
    test_mode_names();
    test_vbus_priority();
    test_radio_link();
    test_hid_release_all();
    test_link_loss_release();
    test_pair_timeout();
    test_rf24pair_persist();
    test_cfg_persist();
    test_power_external();
    test_srrc_test_mode();
    test_apply_ident();
    test_ota_state_machine();

    printf("=== checks: %d passed, %d failed ===\n", s_pass, s_fail);
    return (s_fail == 0) ? 0 : 1;
}
