/* 主机端功能验证（二）：port/ch58x 层 —— 接收器（Dongle）角色
 *
 * 与 main_test.c 的分工：
 *   main_test.c  —— port_host.c 顶替整个 port 层，验证 core/（模式状态机 / HID 转发 /
 *                   配对窗口 / 持久化）
 *   port_test.c  —— sdk_stub.c 顶替 WCH SDK，验证 port 层本身
 *                   （NV 布局与读-改-写、GPIO 模式与极性、射频参数翻译、
 *                    厂商回调翻译、休眠判定、USB 透传、配对键）
 *
 * 键盘目标与 UART 数据面（AA55/CRC16、UART1 背压/ISR）已随键盘目标整体移除，
 * 相关用例一并删除。编译运行见 test_host/Makefile 的 `make test-port`。
 * 覆盖不到的：含 WCH SDK 头的 bridge_ch58x_sdk.c（见 sdk_stub.h 保真约定第 4/5 条）。
 */
#include <stdio.h>
#include <string.h>

#include "bridge_ble_multihost.h"
#include "bridge_cfg.h"
#include "bridge_ch58x.h"
#include "bridge_ch58x_sdk.h"
#include "bridge_config.h"
#include "bridge_log.h"
#include "bridge_mode.h"
#include "bridge_port.h"
#include "bridge_rf24pair.h"
#include "bridge_test.h"
#include "bridge_types.h"
#include "sdk_stub.h"

/* ---------------- 迷你测试框架（与 main_test.c 一致） ---------------- */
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

/* NV 配置区基址：DataFlash(0x70000) + 0x7000（与 bridge_port_ch58x.c 一致） */
#define NV_TEST_BASE  0x77000u

/* ---------------- HAL 桩 ----------------
 * port_hid_release_all() 的目标侧实现在 port/ch58x/bridge_usb_ch58x.c（SDK 边界，
 * 不参与 test-port 构建），而 core/bridge_hid.c 仍引用它；此处补一个计数桩保证
 * 可链接。其调用语义（切模式 / 断链前先全键释放）由 test-core 断言。 */
static uint32_t s_hid_release_cnt;

void port_hid_release_all(void) { s_hid_release_cnt++; }

/* ---------------- 用例 ---------------- */

/* 必须是本进程第一次触发 UART0 写入（port 层静态 s_log_ready 只在首次调用时置位） */
static void test_log_lazy_init(void)
{
    CASE("日志 UART0 惰性初始化（release 不白占 UART0）");

    CHECK_EQ(stub_u0_init_count(), 0u);
    CHECK_EQ(stub_u1_baud(), 0u);           /* 接收器侧桥数据面串口不存在 */

    port_log_write("A", 1u);
    CHECK_EQ(stub_u0_init_count(), 1u);
    CHECK_EQ(stub_u0_baud(), BRIDGE_LOG_BAUD);
    CHECK_EQ(g_stub_u0_tx_len, 1u);
    CHECK_EQ(g_stub_u0_tx[0], 'A');

    port_log_write("B", 1u);
    CHECK_EQ(stub_u0_init_count(), 1u);     /* 只初始化一次 */
    CHECK_EQ(g_stub_u0_tx_len, 2u);
    CHECK_EQ(g_stub_u0_tx[1], 'B');

    port_log_write(0, 3u);                  /* 空指针：不得崩 */
    port_log_write("C", 0u);                /* 零长度：不得崩 */
    CHECK_EQ(g_stub_u0_tx_len, 2u);
}

static void test_nv_rw(void)
{
    uint8_t w[64], r[64], n2[64], n3[64], n4[64];

    CASE("NV：槽地址 / 256B 读-改-写 / 邻槽保护");

    stub_flash_clear();
    memset(w, 0xA5u, sizeof(w));
    memset(r, 0, sizeof(r));

    CHECK_EQ(port_nv_write(3u, w, 64u), BRIDGE_OK);
    CHECK_EQ(stub_flash_erase_count(), 1u);
    CHECK_EQ(stub_flash_write_count(), 1u);

    /* 槽地址 = DataFlash 0x70000 + 0x7000 + id*64 */
    CHECK_EQ(stub_flash_peek(NV_TEST_BASE + (3u * 64u), r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, w, 64u) == 0);

    memset(r, 0, sizeof(r));
    CHECK_EQ(port_nv_read(3u, r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, w, 64u) == 0);

    /* 同一 256B 块内（槽 2/3）与跨块（槽 4）：邻槽必须被保留 */
    memset(n2, 0x11u, sizeof(n2));
    memset(n3, 0x22u, sizeof(n3));
    memset(n4, 0x33u, sizeof(n4));

    CHECK_EQ(port_nv_write(2u, n2, 64u), BRIDGE_OK);
    memset(r, 0, sizeof(r));
    CHECK_EQ(port_nv_read(3u, r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, w, 64u) == 0);              /* 槽 3 未被槽 2 的擦除破坏 */

    CHECK_EQ(port_nv_write(3u, n3, 64u), BRIDGE_OK);
    CHECK_EQ(port_nv_write(4u, n4, 64u), BRIDGE_OK);
    memset(r, 0, sizeof(r));
    CHECK_EQ(port_nv_read(2u, r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, n2, 64u) == 0);
    memset(r, 0, sizeof(r));
    CHECK_EQ(port_nv_read(3u, r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, n3, 64u) == 0);
    memset(r, 0, sizeof(r));
    CHECK_EQ(port_nv_read(4u, r, 64u), BRIDGE_OK);
    CHECK(memcmp(r, n4, 64u) == 0);

    /* 每次写 = 1 次 256B 擦 + 1 次 256B 写 */
    CHECK_EQ(stub_flash_erase_count(), 4u);
    CHECK_EQ(stub_flash_write_count(), 4u);
}

static void test_nv_param_and_errors(void)
{
    uint8_t w[64], r[64];

    CASE("NV：参数校验与 IO 故障传播");

    memset(w, 0x77u, sizeof(w));
    memset(r, 0, sizeof(r));

    CHECK_EQ(port_nv_read(0u, r, 8u), BRIDGE_ERR_PARAM);    /* id 0 保留 */
    CHECK_EQ(port_nv_write(0u, w, 8u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_nv_read(64u, r, 8u), BRIDGE_ERR_PARAM);   /* 64 槽 → id 最大 63 */
    CHECK_EQ(port_nv_write(64u, w, 8u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_nv_read(1u, r, 65u), BRIDGE_ERR_PARAM);   /* 超过槽大小 64B */
    CHECK_EQ(port_nv_read(1u, 0, 8u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_nv_write(1u, 0, 8u), BRIDGE_ERR_PARAM);

    CHECK_EQ(port_nv_read(63u, r, 64u), BRIDGE_OK);         /* 末槽不越界 */
    CHECK_EQ(port_nv_write(63u, w, 64u), BRIDGE_OK);

    stub_flash_fail_erase(true);
    CHECK_EQ(port_nv_write(5u, w, 64u), BRIDGE_ERR_IO);
    stub_flash_fail_erase(false);

    stub_flash_fail_write(true);
    CHECK_EQ(port_nv_write(5u, w, 64u), BRIDGE_ERR_IO);
    stub_flash_fail_write(false);
}

static void test_vbus_absent(void)
{
    CASE("电源检测：桥不采样电池，VBUS 恒不报告");

    /* 电池电量与充电状态只走外部输入（core/bridge_power.c），port 层不提供采样。
     * 接收器恒由 USB 供电，若报告 VBUS 会永久拒绝无线模式（pinmap 第 5 章）。 */
    CHECK(!port_vbus_present());
}

static void test_gpio(void)
{
    CASE("GPIO 初始化模式与输出极性");

    stub_reset();
    port_gpio_init();

    /* ISP 配置脚量产必须为高：外部 10k 上拉 + 内部上拉兜底 */
    CHECK_EQ(stub_gpio_mode(BRIDGE_PIN_ISP_CFG_PORT, BRIDGE_PIN_ISP_CFG_NUM),
             STUB_GPIO_IN_PU);

    /* 接收器：LED_STAT 输出、PAIR_KEY 上拉输入 */
    CHECK_EQ(stub_gpio_mode(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM),
             STUB_GPIO_OUT);
    CHECK(!stub_gpio_get_out(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM));
    CHECK_EQ(stub_gpio_mode(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM),
             STUB_GPIO_IN_PU);

    /* 未使用引脚：推挽输出低。SDI（PB14/PB15）与 RST#（PB23）严禁改动 */
    CHECK_EQ(stub_gpio_mode('B', 14), STUB_GPIO_IN_PU);   /* SDI TIO 未被改动 */
    CHECK_EQ(stub_gpio_mode('B', 15), STUB_GPIO_IN_PU);   /* SDI TCK 未被改动 */
    CHECK_EQ(stub_gpio_mode('B', 23), STUB_GPIO_IN_PU);   /* RST# 未被改动 */

    /* 接收器闲置引脚必须回到推挽输出低 */
    CHECK_EQ(stub_gpio_mode('B', 4), STUB_GPIO_OUT);      /* PB4  UART0 RX 不用 */
    CHECK(!stub_gpio_get_out('B', 4));
    CHECK_EQ(stub_gpio_mode('B', 12), STUB_GPIO_OUT);
    CHECK(!stub_gpio_get_out('B', 12));
    CHECK_EQ(stub_gpio_mode('B', 13), STUB_GPIO_OUT);
    CHECK(!stub_gpio_get_out('B', 13));
    CHECK_EQ(stub_gpio_mode('A', 8), STUB_GPIO_OUT);      /* PA8  旧 RXD1 → 输出低 */
    CHECK(!stub_gpio_get_out('A', 8));
    CHECK_EQ(stub_gpio_mode('A', 9), STUB_GPIO_OUT);      /* PA9  旧 TXD1 → 输出低 */
    CHECK(!stub_gpio_get_out('A', 9));
    CHECK_EQ(stub_gpio_mode('A', 13), STUB_GPIO_OUT);
    CHECK(!stub_gpio_get_out('A', 13));

    port_gpio_set_link(true);
    CHECK(stub_gpio_get_out(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM));
    port_gpio_set_link(false);
    CHECK(!stub_gpio_get_out(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM));
    port_gpio_set_wake(true);           /* 接收器无 WAKE：应为空操作 */
    port_gpio_set_wake(false);
}

static void test_chip_and_system(void)
{
    uint8_t mac[6];
    uint8_t exp[6] = { 0xAAu, 0xBBu, 0xCCu, 0xDDu, 0xEEu, 0xFFu };

    CASE("芯片 MAC / 软复位 / 进 ISP");

    stub_ble_mac_set(exp);
    memset(mac, 0, sizeof(mac));
    CHECK_EQ(port_chip_get_mac(mac), BRIDGE_OK);
    CHECK(memcmp(mac, exp, 6u) == 0);
    CHECK_EQ(port_chip_get_mac(0), BRIDGE_ERR_PARAM);

    {
        uint32_t r0 = stub_reset_count();
        port_reset();
        CHECK_EQ(stub_reset_count(), r0 + 1u);
    }

    {
        uint32_t b0  = stub_boot_count();
        uint32_t ms0 = stub_now_ms();
        port_enter_bootloader();
        CHECK_EQ(stub_boot_count(), b0 + 1u);
        CHECK_EQ(stub_gpio_mode(BRIDGE_PIN_ISP_CFG_PORT, BRIDGE_PIN_ISP_CFG_NUM),
                 STUB_GPIO_OUT);
        CHECK(!stub_gpio_get_out(BRIDGE_PIN_ISP_CFG_PORT, BRIDGE_PIN_ISP_CFG_NUM));
        CHECK_EQ(stub_now_ms(), ms0 + 2u);      /* 拉低 ISP 脚后延时 2ms 再复位 */
    }
}

/* ---------------- 射频用例公共基线 ---------------- */

/* 干净的射频基线：core 全量初始化后，把两条射频都置为「未初始化」。
 * 注意 port 层的 s_up[]/s_active_radio 是文件级静态，stub_reset() 不会清它们，
 * 故每个射频用例都必须经本函数重新建立确定状态。 */
static void radio_baseline(void)
{
    stub_reset();
    bridge_ch58x_init();                /* 内置 bridge_app_init → 接收器缺省 2.4G */
    (void)port_radio_deinit(BRIDGE_RADIO_BLE);
    (void)port_radio_deinit(BRIDGE_RADIO_2G4);
    stub_radio_obs_reset();             /* 只清抓包与计数，不动已初始化/链路状态 */
}

static void test_radio_init(void)
{
    CASE("射频初始化/反初始化：参数、幂等、IO 故障传播");

    radio_baseline();

    CHECK_EQ(port_radio_init(BRIDGE_RADIO_NONE), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_init(3u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_deinit(BRIDGE_RADIO_NONE), BRIDGE_ERR_PARAM);

    /* BLE：按 cfg 应用广播名与连接间隔（port 层代码路径与角色无关） */
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_init_count(), 1u);
    CHECK_EQ(stub_ble_adv_name_mac(), 1);      /* cfg 默认 adv_name_with_mac=1 */
    CHECK_EQ(stub_ble_interval_units(), 6);    /* cfg 默认 conn_interval=6 → 7.5ms */
    CHECK(!port_radio_is_connected(BRIDGE_RADIO_BLE));

    /* 幂等：core 的模式事务可能重复调用 */
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_init_count(), 1u);

    CHECK_EQ(port_radio_deinit(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_deinit_count(), 1u);
    CHECK_EQ(port_radio_deinit(BRIDGE_RADIO_BLE), BRIDGE_OK);   /* 幂等 */
    CHECK_EQ(stub_ble_deinit_count(), 1u);

    /* 2.4G：厂商初始化失败必须向上传播（core 据此判定模式切换失败） */
    stub_rf24_fail_init(true);
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_ERR_IO);
    CHECK_EQ(stub_rf24_init_count(), 0u);
    stub_rf24_fail_init(false);
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_OK);
    CHECK_EQ(stub_rf24_init_count(), 1u);
    CHECK_EQ(port_radio_deinit(BRIDGE_RADIO_2G4), BRIDGE_OK);
    CHECK_EQ(stub_rf24_deinit_count(), 1u);

    /* 协议版本查询：未知类型返回 0 */
    CHECK_EQ(port_radio_protocol_ver(BRIDGE_RADIO_NONE), 0u);
    CHECK_EQ(port_radio_protocol_ver(BRIDGE_RADIO_BLE), 1u);
    CHECK_EQ(port_radio_protocol_ver(BRIDGE_RADIO_2G4), 2u);
}

static void test_radio_send(void)
{
    uint8_t p[2] = { 0x11u, 0x22u };
    uint8_t kbd8[BRIDGE_REPORT_KEYBOARD_LEN] = { 0 };
    uint8_t mouse4[BRIDGE_REPORT_MOUSE_LEN]  = { 0 };

    CASE("射频发送：参数校验与链路状态门");

    radio_baseline();

    CHECK_EQ(port_radio_send(BRIDGE_RADIO_NONE, p, 2u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_send(3u, p, 2u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, 0, 2u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, p, 0u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, p, 2u), BRIDGE_ERR_STATE);  /* 未初始化 */
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_2G4, p, 2u), BRIDGE_ERR_STATE);

    CHECK_EQ(port_radio_init(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, p, 2u), BRIDGE_ERR_STATE);  /* 已初始化未连接 */

    stub_ble_set_connected(true);
    CHECK(port_radio_is_connected(BRIDGE_RADIO_BLE));
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, p, 2u), BRIDGE_OK);
    CHECK_EQ(g_stub_ble_tx_len, 2u);
    CHECK_EQ(g_stub_ble_tx[0], 0x11u);
    CHECK_EQ(g_stub_ble_tx[1], 0x22u);
    CHECK_EQ(g_stub_ble_tx_rid, 2u);   /* 2B → 多媒体 Report ID */

    /* BLE：按报文长度选 HOGP Report ID（bridge_ble_hidsvc.h） */
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, kbd8, BRIDGE_REPORT_KEYBOARD_LEN), BRIDGE_OK);
    CHECK_EQ(g_stub_ble_tx_rid, 1u);   /* 8B → 键盘 Report ID */
    /* 4B 鼠标在 BLE 侧无对应报表 */
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_BLE, mouse4, BRIDGE_REPORT_MOUSE_LEN),
             BRIDGE_ERR_UNSUPPORTED);

    CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_OK);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_2G4, p, 2u), BRIDGE_ERR_STATE);
    stub_rf24_set_connected(true);
    CHECK(port_radio_is_connected(BRIDGE_RADIO_2G4));
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_2G4, p, 2u), BRIDGE_OK);
    CHECK_EQ(g_stub_rf24_tx_len, 2u);

    /* 厂商发送失败 → 向上报 IO 错误（core 会转成 HID 转发失败） */
    stub_rf24_fail_send(true);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_2G4, p, 2u), BRIDGE_ERR_IO);
    stub_rf24_fail_send(false);
    CHECK_EQ(port_radio_send(BRIDGE_RADIO_2G4, p, 2u), BRIDGE_OK);
}

static void test_radio_pair_profile(void)
{
    CASE("射频配对 / profile / 解除绑定");

    radio_baseline();

    CHECK_EQ(port_radio_pair_start(BRIDGE_RADIO_NONE), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_pair_start(BRIDGE_RADIO_BLE), BRIDGE_ERR_STATE);
    CHECK_EQ(port_radio_pair_start(BRIDGE_RADIO_2G4), BRIDGE_ERR_STATE);

    /* 停配对窗口：同样按参数/状态校验 */
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_NONE), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_BLE), BRIDGE_ERR_STATE);
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_2G4), BRIDGE_ERR_STATE);

    /* profile 是 BLE 独有概念 */
    CHECK_EQ(port_radio_connect_profile(BRIDGE_RADIO_2G4, 1u), BRIDGE_ERR_UNSUPPORTED);
    CHECK_EQ(port_radio_connect_profile(BRIDGE_RADIO_BLE, 1u), BRIDGE_ERR_STATE);

    CHECK_EQ(port_radio_init(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_OK);

    CHECK_EQ(port_radio_pair_start(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_pair_count(), 1u);
    CHECK_EQ(port_radio_pair_start(BRIDGE_RADIO_2G4), BRIDGE_OK);
    CHECK_EQ(stub_rf24_pair_count(), 1u);

    /* 停配对窗口：BLE 关广播 / 2.4G 停重发，且可重复调用 */
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_pair_stop_count(), 1u);
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_BLE), BRIDGE_OK);
    CHECK_EQ(stub_ble_pair_stop_count(), 2u);
    CHECK_EQ(port_radio_pair_stop(BRIDGE_RADIO_2G4), BRIDGE_OK);
    CHECK_EQ(stub_rf24_pair_stop_count(), 1u);

    CHECK_EQ(port_radio_connect_profile(BRIDGE_RADIO_BLE, 0u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_connect_profile(BRIDGE_RADIO_BLE,
                                        (uint8_t)(BRIDGE_MAX_BLE_PROFILE + 1u)),
             BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_connect_profile(BRIDGE_RADIO_BLE, 3u), BRIDGE_OK);
    CHECK_EQ(stub_ble_profile(), 3);

    /* 解绑：BLE 透传 profile（0xFF = 全部）；2.4G 无 profile 概念 */
    CHECK_EQ(port_radio_unpair(BRIDGE_RADIO_BLE, 2u), BRIDGE_OK);
    CHECK_EQ(stub_ble_unpair_profile(), 2);
    CHECK_EQ(port_radio_unpair(BRIDGE_RADIO_BLE, 0xFFu), BRIDGE_OK);
    CHECK_EQ(stub_ble_unpair_profile(), 0xFF);

    {
        uint32_t u0 = stub_rf24_unpair_count();
        CHECK_EQ(port_radio_unpair(BRIDGE_RADIO_2G4, 0u), BRIDGE_OK);
        CHECK_EQ(stub_rf24_unpair_count(), u0 + 1u);
    }
}

static void test_radio_report_period(void)
{
    CASE("上报周期翻译（BLE 1.25ms 单位）/ SRRC 定频路由");

    radio_baseline();

    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_NONE, 10u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_BLE, 0u), BRIDGE_ERR_PARAM);
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_2G4, 0u), BRIDGE_ERR_PARAM);

    /* BLE：连接间隔单位 1.25ms → units = ms*4/5 */
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_BLE, 10u), BRIDGE_OK);
    CHECK_EQ(stub_ble_interval_units(), 8);
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_BLE, 8u), BRIDGE_OK);
    CHECK_EQ(stub_ble_interval_units(), 6);                 /* 8ms → 6 单位 = 7.5ms */

    /* 非法毫秒值不得下发：1ms → 0 单位；400ms → 320 单位 > 255 */
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_BLE, 1u), BRIDGE_ERR_PARAM);
    CHECK_EQ(stub_ble_interval_units(), 6);
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_BLE, 400u), BRIDGE_ERR_PARAM);
    CHECK_EQ(stub_ble_interval_units(), 6);

    /* 2.4G：直传毫秒，目标 1ms（D5），不做单位换算 */
    CHECK_EQ(port_radio_set_report_period_ms(BRIDGE_RADIO_2G4, 1u), BRIDGE_OK);
    CHECK_EQ(stub_rf24_period_ms(), 1);

    /* SRRC 定频（D9）：只有 BLE 侧可实现；NONE = 停止 */
    CHECK_EQ(port_radio_test_mode(BRIDGE_RADIO_2G4, 19u, 2u), BRIDGE_ERR_UNSUPPORTED);
    CHECK_EQ(port_radio_test_mode(BRIDGE_RADIO_BLE, 19u, 2u), BRIDGE_OK);
    CHECK_EQ(stub_ble_test_ch(), 19);
    CHECK_EQ(port_radio_test_mode(BRIDGE_RADIO_NONE, 0u, 0u), BRIDGE_OK);
}

static void test_radio_event(void)
{
    CASE("射频链路事件 → core 模式 / LED 联动");

    radio_baseline();
    CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_OK);

    CHECK(!bridge_mode_is_connected());
    bridge_ch58x_radio_evt(BRIDGE_RADIO_EVT_CONNECTED);
    CHECK(bridge_mode_is_connected());
    /* 连接状态以厂商/协议栈为准，回调只做事件通知 */
    CHECK(!port_radio_is_connected(BRIDGE_RADIO_2G4));
    CHECK(stub_gpio_get_out(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM));

    /* 未定义事件不得改变状态 */
    bridge_ch58x_radio_evt(0x7Fu);
    CHECK(bridge_mode_is_connected());

    bridge_ch58x_radio_evt(BRIDGE_RADIO_EVT_DISCONNECTED);
    CHECK(!bridge_mode_is_connected());
    CHECK(!stub_gpio_get_out(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM));
}

/* ---------------- 厂商回调翻译用例 ---------------- */

static void test_callback_translation(void)
{
    uint32_t u0;

    CASE("厂商回调 → 桥内部翻译（bridge_ch58x_callbacks.c）");

    radio_baseline();

    /* 接收器：键盘经 2.4G 上行的 HID 报文 → USB HID 转发主机 */
    u0 = stub_usb_init_count();
    CHECK_EQ(sdk_usb_init(), BRIDGE_OK);
    CHECK_EQ(stub_usb_init_count(), u0 + 1u);
    stub_usb_set_configured(true);

    {
        uint8_t rep[8] = { 0u, 0u, 0x04u, 0u, 0u, 0u, 0u, 0u };

        sdk_rf24_on_recv(rep, 8u);
        CHECK_EQ(g_stub_usb_tx_len, 8u);
        CHECK(memcmp(g_stub_usb_tx, rep, 8u) == 0);

        /* BLE 侧的 LED Output Report 同样经 USB 上行 */
        g_stub_usb_tx_len = 0u;
        sdk_ble_on_led_report(0x07u);
        CHECK_EQ(g_stub_usb_tx_len, 1u);
        CHECK_EQ(g_stub_usb_tx[0], 0x07u);

        /* 非法入参不得触碰 USB */
        g_stub_usb_tx_len = 0u;
        sdk_rf24_on_recv(0, 0u);
        sdk_rf24_on_recv(rep, 0u);
        CHECK_EQ(g_stub_usb_tx_len, 0u);

        /* 心跳包（类型前缀 0x03）：仅保活，不得派发为 HID */
        g_stub_usb_tx_len = 0u;
        {
            uint8_t hb = BRIDGE_RADIO_PKT_HEARTBEAT;
            sdk_rf24_on_recv(&hb, 1u);
        }
        CHECK_EQ(g_stub_usb_tx_len, 0u);

        /* 透传类型前缀（0x02）：去前缀后经 USB Raw HID 上行主机 */
        g_stub_usb_tx_len = 0u;
        {
            uint8_t tp[3] = { BRIDGE_RADIO_PKT_TUNNEL, 0xAAu, 0xBBu };
            sdk_rf24_on_recv(tp, 3u);
        }
        CHECK_EQ(g_stub_usb_tx_len, 2u);
        CHECK_EQ(g_stub_usb_tx[0], 0xAAu);
        CHECK_EQ(g_stub_usb_tx[1], 0xBBu);

        /* HID 类型前缀（0x01）：去前缀后为 8B 键盘报文 */
        g_stub_usb_tx_len = 0u;
        {
            uint8_t hp[9] = { BRIDGE_RADIO_PKT_HID };
            sdk_rf24_on_recv(hp, 9u);
        }
        CHECK_EQ(g_stub_usb_tx_len, 8u);

        /* 主机下发的 LED 状态 → 经 2.4G 回传键盘 */
        CHECK_EQ(port_radio_init(BRIDGE_RADIO_2G4), BRIDGE_OK);
        stub_rf24_set_connected(true);
        sdk_usb_on_led_report(0x05u);
        CHECK_EQ(g_stub_rf24_tx_len, 1u);
        CHECK_EQ(g_stub_rf24_tx[0], 0x05u);

        /* 2.4G 未连接时静默丢弃（sdk_rf24_send → STATE），抓包不刷新 */
        stub_rf24_set_connected(false);
        sdk_usb_on_led_report(0x06u);
        CHECK_EQ(g_stub_rf24_tx_len, 1u);
        CHECK_EQ(g_stub_rf24_tx[0], 0x05u);

        /* 主机挂起/恢复（USB 边沿，sdk_usb_poll 内检测）→ 经 2.4G 下发键盘 */
        stub_rf24_set_connected(true);
        g_stub_rf24_tx_len = 0u;
        sdk_usb_on_host_power(true);
        CHECK_EQ(g_stub_rf24_tx_len, 1u);
        CHECK_EQ(g_stub_rf24_tx[0], BRIDGE_HOST_SUSPEND);
        sdk_usb_on_host_power(false);
        CHECK_EQ(g_stub_rf24_tx[0], BRIDGE_HOST_AWAKE);
    }

    /* 链路回调（厂商 2.4G 用例）→ core 模式状态机 */
    sdk_rf24_on_link(true);
    CHECK(bridge_mode_is_connected());
    sdk_rf24_on_link(false);
    CHECK(!bridge_mode_is_connected());
}

/* ---------------- 透传通道（接收器：USB Raw HID） ---------------- */

static void test_tunnel_usb(void)
{
    CASE("VIA 透传：接收器出/入站均走 USB Raw HID");

    radio_baseline();
    CHECK_EQ(sdk_usb_init(), BRIDGE_OK);
    stub_usb_set_configured(true);

    {
        const uint8_t d[3] = { 0x01u, 0x02u, 0x03u };

        g_stub_usb_tx_len = 0u;
        CHECK_EQ(port_tunnel_send(BRIDGE_TUNNEL_BLE, d, 3u), BRIDGE_OK);
        CHECK_EQ(g_stub_usb_tx_len, 3u);
        CHECK(memcmp(g_stub_usb_tx, d, 3u) == 0);

        g_stub_usb_tx_len = 0u;
        CHECK_EQ(port_tunnel_send(BRIDGE_TUNNEL_USB, d, 3u), BRIDGE_OK);
        CHECK_EQ(g_stub_usb_tx_len, 3u);

        /* 参数校验：空指针 / 零长度 */
        CHECK_EQ(port_tunnel_send(BRIDGE_TUNNEL_USB, 0, 3u), BRIDGE_ERR_PARAM);
        CHECK_EQ(port_tunnel_send(BRIDGE_TUNNEL_USB, d, 0u), BRIDGE_ERR_PARAM);

        /* 入站（键盘方向的透传）同样送 USB Raw HID */
        g_stub_usb_tx_len = 0u;
        bridge_ch58x_radio_tunnel_in(BRIDGE_TUNNEL_BLE, d, 3u);
        CHECK_EQ(g_stub_usb_tx_len, 3u);
    }
}

/* ---------------- 2.4G 配对 / 绑定用例 ---------------- */

static void test_rf24_pairing(void)
{
    CASE("2.4G 配对：PAIR_REQ → 落盘 + 应答 + 建链");

    radio_baseline();
    stub_rf24_set_connected(false);

    /* 进入 2.4G 配对窗口（配对键 / 上位机同路径） */
    CHECK_EQ(bridge_mode_request((uint8_t)MODE_2G4_PAIR, true), BRIDGE_OK);
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);

    bridge_rf24pair_forget();
    CHECK(!bridge_rf24pair_is_bound());

    g_stub_rf24_tx_len = 0u;
    {
        uint8_t req[9] = { RF24_PAIR_REQ,
                           0x33u, 0x44u, 0xABu, 0xCDu,     /* kbd_id */
                           0x01u, 0x02u, 0x03u, 0x04u };   /* rand   */
        uint8_t frame[10];
        frame[0] = BRIDGE_RADIO_PKT_PAIR;
        memcpy(&frame[1], req, 9u);
        sdk_rf24_on_recv(frame, 10u);
    }
    CHECK(bridge_rf24pair_is_bound());
    CHECK(bridge_rf24pair_link_id() != 0u);
    CHECK_EQ(g_stub_rf24_tx_len, 13u);
    CHECK_EQ(g_stub_rf24_tx[0], RF24_PAIR_RESP);
    CHECK_EQ(g_stub_rf24_tx[1], 0x33u);     /* 回显 kbd_id */
    CHECK_EQ(g_stub_rf24_tx[5], 0x01u);     /* 回显 rand */
    CHECK_EQ(bridge_mode_get(), MODE_2G4);  /* 绑定完成退出配对窗口 */
    CHECK(bridge_mode_is_connected());
}

/* ---------------- 休眠判定 ---------------- */

static void test_sleep_decision(void)
{
    CASE("休眠判定：仅 MODE_SLEEP / MANUAL 需许可 / SRRC 期间禁眠");

    radio_baseline();
    CHECK_EQ(bridge_cfg_set_sleep_policy(BRIDGE_SLEEP_POLICY_AUTO), BRIDGE_OK);

    /* 非 MODE_SLEEP：禁止休眠（须维持 USB 服务与链路事件） */
    CHECK(bridge_mode_get() != MODE_SLEEP);
    CHECK(!bridge_ch58x_can_sleep());

    CHECK_EQ(bridge_mode_request((uint8_t)MODE_SLEEP, false), BRIDGE_OK);
    CHECK_EQ(bridge_mode_get(), MODE_SLEEP);
    CHECK(bridge_ch58x_can_sleep());        /* 不再依赖串口发送忙 */

    /* MANUAL（指令控制）：未经 CMD_SLEEP 许可不得睡 */
    CHECK_EQ(bridge_cfg_set_sleep_policy(BRIDGE_SLEEP_POLICY_MANUAL), BRIDGE_OK);
    CHECK(!bridge_ch58x_can_sleep());
    bridge_mode_sleep_permit(true);
    CHECK(bridge_ch58x_can_sleep());
    bridge_mode_sleep_permit(false);
    CHECK_EQ(bridge_cfg_set_sleep_policy(BRIDGE_SLEEP_POLICY_AUTO), BRIDGE_OK);

    /* SRRC 定频发射期间禁止休眠 */
    CHECK_EQ(bridge_test_set_mode(1u, 19u, 2u), BRIDGE_OK);
    CHECK(bridge_test_is_active());
    CHECK(!bridge_ch58x_can_sleep());
    CHECK_EQ(bridge_test_set_mode(0u, 0u, 0u), BRIDGE_OK);
    CHECK(!bridge_test_is_active());
    CHECK(bridge_ch58x_can_sleep());        /* 退出定频后恢复可休眠 */

    {
        uint32_t s0 = stub_sleep_count();
        bridge_ch58x_sleep();
        CHECK_EQ(stub_sleep_count(), s0 + 1u);
        CHECK_EQ(stub_sleep_last_ms(), 1000u);   /* 与 1s 心跳周期对齐 */
        CHECK(!stub_wdog_suspended());           /* 唤醒后必须重挂看门狗 */
    }
}

static void test_shallow_sleep(void)
{
    CASE("浅睡：接收器恒禁浅睡（USB 需持续服务）");

    radio_baseline();
    CHECK(!bridge_ch58x_shallow_ok());

    {
        uint32_t s0 = stub_sleep_count();
        bridge_ch58x_idle();                /* 非 MODE_SLEEP：不得进任何睡眠 */
        CHECK_EQ(stub_sleep_count(), s0);
    }
}

/* ---------------- 固件升级端口钩子 ---------------- */

static void test_fw_port(void)
{
    uint8_t d[4] = { 1u, 2u, 3u, 4u };

    CASE("固件升级端口：App 经 USB HID 收 FW_* → sdk 桩联动");

    CHECK_EQ(port_fw_begin(0u), BRIDGE_ERR_PARAM);        /* 长度 0 拒绝 */
    CHECK_EQ(port_fw_write(0u, d, 4u), BRIDGE_ERR_STATE); /* 未开始 */
    CHECK_EQ(port_fw_begin(64u), BRIDGE_OK);
    CHECK_EQ(port_fw_write(0u, d, 4u), BRIDGE_OK);
    CHECK_EQ(port_fw_write(0u, d, 4u), BRIDGE_ERR_PARAM); /* 偏移必须顺序推进 */
    port_fw_abort();
}

#if BRIDGE_BOARD_HAS_PAIR_KEY
static void test_pair_key(void)
{
    CASE("配对键：20ms 去抖 → 2.4G 配对窗口");

    radio_baseline();

    /* 按下（低有效）但不足去抖窗口：不得触发 */
    stub_gpio_set_in(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM, false);
    stub_advance_ms(1u);
    bridge_ch58x_loop();
    CHECK(bridge_mode_get() != MODE_2G4_PAIR);

    /* 持续按下跨过 20ms：进入 2.4G 配对窗口并触发厂商配对流程 */
    stub_advance_ms(30u);
    bridge_ch58x_loop();
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);
    CHECK(stub_rf24_init_count() >= 1u);
    CHECK(stub_rf24_pair_count() >= 1u);

    /* 松开不改变已进入的配对窗口 */
    stub_gpio_set_in(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM, true);
    stub_advance_ms(30u);
    bridge_ch58x_loop();
    CHECK_EQ(bridge_mode_get(), MODE_2G4_PAIR);
}
#endif

/* ---------------- BLE 多主机 4 槽标志（bridge_ble_multihost） ---------------- */

static void test_ble_multihost(void)
{
    CASE("BLE 多主机 4 槽标志");

    stub_flash_clear();
    bridge_mh_init();

    /* 初始：无任何已配对 Profile */
    for (uint8_t p = 1u; p <= BRIDGE_MH_PROFILE_MAX; p++) {
        CHECK(!bridge_mh_has(p));
    }
    CHECK_EQ(bridge_mh_active(), 0);

    /* 非法入参 */
    CHECK_EQ(bridge_mh_mark_bound(0u), BRIDGE_MH_ERR_PARAM);
    CHECK_EQ(bridge_mh_mark_bound(5u), BRIDGE_MH_ERR_PARAM);
    CHECK_EQ(bridge_mh_set_active(0u), BRIDGE_MH_ERR_PARAM);
    CHECK_EQ(bridge_mh_erase(5u), BRIDGE_MH_ERR_PARAM);

    /* 标记 slot1 已配对 → has=1 且成为活跃槽 */
    CHECK_EQ(bridge_mh_mark_bound(1u), BRIDGE_MH_OK);
    CHECK(bridge_mh_has(1u));
    CHECK_EQ(bridge_mh_active(), 1u);

    /* 标记 slot2 → slot1 保持，活跃槽变为 2（多主机互不覆盖） */
    CHECK_EQ(bridge_mh_mark_bound(2u), BRIDGE_MH_OK);
    CHECK(bridge_mh_has(1u) && bridge_mh_has(2u));
    CHECK_EQ(bridge_mh_active(), 2u);

    /* 切活跃槽不影响已配对标志 */
    CHECK_EQ(bridge_mh_set_active(1u), BRIDGE_MH_OK);
    CHECK_EQ(bridge_mh_active(), 1u);
    CHECK(bridge_mh_has(2u));

    /* 掉电重载：init 从 NV 索引表恢复 */
    bridge_mh_init();
    CHECK(bridge_mh_has(1u) && bridge_mh_has(2u));
    CHECK_EQ(bridge_mh_active(), 1u);

    /* 解除单槽：slot1 标记清 0，且它是活跃槽 → last_active 归 0；slot2 仍在 */
    CHECK_EQ(bridge_mh_erase(1u), BRIDGE_MH_OK);
    CHECK(!bridge_mh_has(1u));
    CHECK(bridge_mh_has(2u));
    CHECK_EQ(bridge_mh_active(), 0u);

    /* 索引表 CRC 失效（模拟写坏）→ init 重建空表（掉电保护） */
    {
        uint32_t addr = NV_TEST_BASE + (uint32_t)BRIDGE_NV_ID_MH_IDX * 64u + 4u;
        uint8_t  bad  = 0x00u;                  /* 覆盖 status[1]，使 CRC 不符 */
        stub_flash_poke(addr, &bad, 1u);
        bridge_mh_init();
        CHECK(!bridge_mh_has(2u));
        CHECK_EQ(bridge_mh_active(), 0u);
    }

    /* 解除全部 */
    CHECK_EQ(bridge_mh_mark_bound(1u), BRIDGE_MH_OK);
    CHECK_EQ(bridge_mh_erase_all(), BRIDGE_MH_OK);
    for (uint8_t p = 1u; p <= BRIDGE_MH_PROFILE_MAX; p++) {
        CHECK(!bridge_mh_has(p));
    }
    CHECK_EQ(bridge_mh_active(), 0u);
}

static void test_ble_slots(void)
{
    uint8_t s[5];

    CASE("BLE 多主机槽状态查询 port_ble_slots");

    CHECK_EQ(port_ble_slots(NULL), BRIDGE_ERR_PARAM);
    /* 接收器不承载 BLE 主机绑定 → UNSUPPORTED */
    CHECK_EQ(port_ble_slots(s), BRIDGE_ERR_UNSUPPORTED);
}

int main(void)
{
    printf("=== CH582F bridge port test (board=%s, role=dongle) ===\n",
           BRIDGE_BOARD_NAME);

    /* 必须首个运行：port 层的日志 UART0 惰性初始化全程只发生一次 */
    stub_reset();
    test_log_lazy_init();

    test_nv_rw();
    test_nv_param_and_errors();
    test_vbus_absent();
    test_gpio();
    test_chip_and_system();

    test_radio_init();
    test_radio_send();
    test_radio_pair_profile();
    test_radio_report_period();
    test_radio_event();
    test_callback_translation();
    test_tunnel_usb();
    test_rf24_pairing();
    test_ble_multihost();
    test_ble_slots();
    test_sleep_decision();
    test_shallow_sleep();
    test_fw_port();
#if BRIDGE_BOARD_HAS_PAIR_KEY
    test_pair_key();
#endif

    printf("=== checks: %d passed, %d failed ===\n", s_pass, s_fail);
    return (s_fail == 0) ? 0 : 1;
}
