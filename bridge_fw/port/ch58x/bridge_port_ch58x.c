/* CH58x 芯片适配层：实现 hal/bridge_port.h，并提供 app/ 层入口 bridge_chip.h
 *
 * 本文件**不含任何 SDK 头文件**，只通过 bridge_ch58x_sdk.h 访问硬件，
 * 因此可在 PC 上用 test_host/sdk_stub.c 顶替后编译运行（见 test_host/port_test.c）。
 *
 * 引脚依据：wireless/bridge_fw/docs/pinmap_ch58x.md 第 3/4 章，宏定义在 app/dongle/bridge_board.h。
 * 注意：键盘侧 UART 数据面（AA55 协议）已随键盘目标移除，本工程仅剩接收器。
 */
#include <string.h>

#include "bridge_port.h"
#include "bridge_chip.h"
#include "bridge_ch58x.h"
#include "bridge_ch58x_sdk.h"
#include "bridge_config.h"
#include "bridge_log.h"
#include "bridge_types.h"
#include "bridge_mode.h"
#include "bridge_test.h"
#include "bridge_app.h"
#include "bridge_ota.h"
#include "bridge_ble_multihost.h" /* BLE 多主机槽状态（port_ble_slots） */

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

/* ============================ 非易失存储 ============================ */

/* NV 布局（DataFlash 32KB，0x70000~0x77FFF）：
 *   0x70000 + 0x0000 ~ 0x6FFF  留给 BLE 协议栈（除下方 SNV 外的其它用途）
 *   0x70000 + 0x7000 ~ 0x7FFF  本工程配置区（4KB，64 槽 × 64B）
 * 其中槽 48..63（绝对地址 0x77C00~0x77FFF，1024B）是 SDK GAPBondMgr 的 SNV 区
 * （HAL/config.h：BLE_SNV_ADDR/BLE_SNV_BLOCK/BLE_SNV_NUM=4），应用布局已将其预留，
 * 见 core/bridge_config.h「应用 NV 全槽分配」；应用侧禁止占用。
 * OTA 标志页（bridge_ota_layout.h：BRIDGE_OTA_FLAG_REL=0x7200）落在
 * 槽 8..11（绝对 0x77200~0x772FF），位于预留区 5..24，与上述三者互不重叠。
 */
#define NV_REGION_OFF   0x7000u
#define NV_REGION_SIZE  0x1000u
#define NV_SLOT_SIZE    64u
#define NV_SLOT_MAX     (NV_REGION_SIZE / NV_SLOT_SIZE)   /* 64 */

static uint32_t nv_slot_addr(uint16_t id)
{
    return (uint32_t)SDK_DATAFLASH_BASE + NV_REGION_OFF + ((uint32_t)id * NV_SLOT_SIZE);
}

static bool nv_slot_valid(uint16_t id, uint16_t len)
{
    return (id >= 1u) && (id < NV_SLOT_MAX) && (len <= NV_SLOT_SIZE);
}

int port_nv_read(uint16_t id, void *buf, uint16_t len)
{
    if (buf == 0 || !nv_slot_valid(id, len)) {
        return BRIDGE_ERR_PARAM;
    }
    return sdk_flash_read(nv_slot_addr(id), buf, len);
}

int port_nv_write(uint16_t id, const void *buf, uint16_t len)
{
    uint8_t  page[SDK_FLASH_ERASE_UNIT];
    uint32_t addr;
    uint32_t blk;
    uint16_t in_blk;

    if (buf == 0 || !nv_slot_valid(id, len)) {
        return BRIDGE_ERR_PARAM;
    }

    addr = nv_slot_addr(id);
    blk  = addr & ~(uint32_t)(SDK_FLASH_ERASE_UNIT - 1u);
    in_blk = (uint16_t)(addr - blk);

    /* 槽大小 64B 整除擦除粒度 256B，故一个槽不会跨块 */
    if ((uint32_t)in_blk + len > SDK_FLASH_ERASE_UNIT) {
        return BRIDGE_ERR_PARAM;
    }

    /* 读-改-写：同一 256B 块内可能还有其它槽，不能整块丢弃 */
    if (sdk_flash_read(blk, page, SDK_FLASH_ERASE_UNIT) != BRIDGE_OK) {
        return BRIDGE_ERR_IO;
    }
    memcpy(&page[in_blk], buf, len);
    if (sdk_flash_erase(blk, SDK_FLASH_ERASE_UNIT) != BRIDGE_OK) {
        return BRIDGE_ERR_IO;
    }
    if (sdk_flash_write(blk, page, SDK_FLASH_ERASE_UNIT) != BRIDGE_OK) {
        return BRIDGE_ERR_IO;
    }
    return BRIDGE_OK;
}

/* ============================ 日志 ============================ */

void port_log_write(const char *s, uint16_t len)
{
    static bool s_log_ready;

    if (s == 0 || len == 0u) {
        return;
    }
    /* 惰性初始化：core 的 bridge_log_init(baud) 不做硬件动作（见 bridge_log.c），
     * UART0 由 port 层在首次真正要输出时初始化，避免 release 构建白占 UART0/PB7 */
    if (!s_log_ready) {
        sdk_uart0_init(BRIDGE_LOG_BAUD);
        s_log_ready = true;
    }
    sdk_uart0_write((const uint8_t *)s, len);
}

/* ============================ GPIO ============================ */

/* 未使用引脚清单：一律配置为推挽输出低，避免悬空输入漏电、受干扰。
 * 约束（见 pinmap_ch58x.md §6 与硬件铁律）：
 *   - PB14/PB15 为两线仿真（SDI 的 TIO/TCK），严禁改动；
 *   - PB23 为 RST#（外部复位输入），非 GPIO，不得驱动；
 *   - 已分配引脚（UART/USB/控制信号/ISP/调试串口）不在此列。 */
typedef struct {
    uint8_t port;   /* 'A' / 'B' */
    uint8_t pin;
} bridge_unused_pin_t;

static const bridge_unused_pin_t s_unused_pins[] = {
#if BRIDGE_BOARD_IS_DONGLE
    /* Dongle：UART1/无电池/无模式选择/无 LINK 等全部闲置 */
    { 'A', 8 }, { 'A', 9 }, { 'A', 10 }, { 'A', 11 },
    { 'A', 12 }, { 'A', 13 }, { 'A', 14 }, { 'A', 15 },
    { 'B', 4 }, { 'B', 12 }, { 'B', 13 },
#else
    /* 键盘侧：未用 32.768kHz 晶振时释放为 GPIO 的 PA10/PA11、PA12、
     *         PB10/PB11（键盘侧不走 USB，USB1 差分对闲置），
     *         以及已裁剪功能的 PB12/PB13（MODE_SEL）、PA13（LINK）、
     *         PA14（BAT_ADC）、PA15（CHRG_STAT）、PB4（UART0 RX） */
    { 'A', 10 }, { 'A', 11 }, { 'A', 12 }, { 'A', 13 },
    { 'A', 14 }, { 'A', 15 },
    { 'B', 4 }, { 'B', 10 }, { 'B', 11 }, { 'B', 12 }, { 'B', 13 },
#endif
};

void port_gpio_init(void)
{
    /* ISP 配置脚：量产必须保持高（外部 10k 上拉 + 内部上拉兜底） */
    sdk_gpio_in_pullup(BRIDGE_PIN_ISP_CFG_PORT, BRIDGE_PIN_ISP_CFG_NUM);

#if BRIDGE_BOARD_IS_DONGLE
    /* Dongle：LED_STAT 输出、PAIR_KEY 上拉输入 */
    sdk_gpio_out_init(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, false);
    sdk_gpio_in_pullup(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM);
#else
    /* 键盘侧：仅 WAKE 输出（唤醒请求）；电量/充电/模式选择均不走 GPIO */
    sdk_gpio_out_init(BRIDGE_PIN_WAKE_PORT, BRIDGE_PIN_WAKE_NUM, false);
#endif

    /* 其余未使用引脚：推挽输出低 */
    for (uint32_t i = 0u;
         i < (uint32_t)(sizeof(s_unused_pins) / sizeof(s_unused_pins[0])); i++) {
        sdk_gpio_out_init(s_unused_pins[i].port, s_unused_pins[i].pin, false);
    }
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
    /* Dongle 用 LED_STAT 指示链路 */
    sdk_gpio_write(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, connected);
#else
    /* 键盘侧无 LINK 线：链路状态只经 EVT_STATE / GET_WIRELESS_STATE 上报 */
    (void)connected;
#endif
}

/* ============================ 电源 / 检测 ============================ */

bool port_vbus_present(void)
{
    /* pinmap 第 5 章：VBUS 由 SK32 检测，桥不参与。
     * Dongle 恒由 USB 供电且 2.4G 是其正常工作模式，故同样不报告 VBUS，
     * 否则 core 的 VBUS 优先仲裁会永久拒绝无线模式。 */
    return false;
}

/* ============================ 芯片信息 ============================ */

int port_chip_get_mac(uint8_t mac[6])
{
    if (mac == 0) {
        return BRIDGE_ERR_PARAM;
    }
    sdk_ble_mac(mac);
    return BRIDGE_OK;
}

/* ============================ BLE 多主机槽状态 ============================ */

/* 4 组 BLE 主机绑定的槽位状态（数据源：bridge_ble_multihost 的 NV 槽索引表）。 */
int port_ble_slots(uint8_t out[5])
{
    if (out == 0) {
        return BRIDGE_ERR_PARAM;
    }
#if BRIDGE_BOARD_IS_DONGLE
    /* Dongle 恒为 2.4G 接收器，不承载 BLE 主机绑定。 */
    return BRIDGE_ERR_UNSUPPORTED;
#else
    uint8_t p;

    for (p = 1u; p <= BRIDGE_MH_PROFILE_MAX; p++) {
        out[p - 1u] = bridge_mh_has(p) ? 1u : 0u;
    }
    out[BRIDGE_MH_PROFILE_MAX] = bridge_mh_active();
    return BRIDGE_OK;
#endif
}

/* ============================ 固件升级（App 收包写 Stage） ============================
 * 键盘侧 App 经 UART 收 FW_*；Dongle 侧 App 经 USB HID 收 FW_*（方案A：全程留在
 * App，避免中途 USB 复位重枚举导致 Chrome 拿不回设备）。两侧都写 Stage，复位后由
 * 常驻 BOOT 统一搬运 Stage→APP_A。 */

int port_fw_begin(uint32_t total_len)
{
    return sdk_fw_begin(total_len);
}

int port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len)
{
    return sdk_fw_write(offset, d, len);
}

void port_fw_finish(uint16_t crc)
{
    sdk_fw_finish(crc);
}

void port_fw_abort(void)
{
    sdk_fw_abort();
}

/* ============================ 系统控制 ============================ */

void port_enter_bootloader(void)
{
    /* CH58x 的 BootLoader 在复位释放时采样 ISP 配置脚（PB22，本板 10k 上拉）：
     * 先尝试把该脚拉低再软复位。若所选 BootLoader 的采样窗口早于 GPIO 失效时刻，
     * 量产恢复必须依赖硬件方式（复位时 PB22 为低），见规格 10.4 / 清单 11.9。
     * TODO(核实)：确认该 SDK/BootLoader 版本是否需要写额外的进 ISP 标志。 */
    sdk_gpio_out_init(BRIDGE_PIN_ISP_CFG_PORT, BRIDGE_PIN_ISP_CFG_NUM, false);
    sdk_delay_ms(2);
    sdk_enter_bootloader();
}

void port_reset(void)
{
    sdk_reset();
}

void port_on_leds(uint8_t led_state)
{
    /* 接收器无键盘指示灯：LED_STAT 由 port_gpio_set_link() 驱动。 */
    (void)led_state;
}

/* ============================ 配对按键（仅 Dongle） ============================ */

#define BRIDGE_PAIR_KEY_DEBOUNCE_MS  20u

#if BRIDGE_BOARD_HAS_PAIR_KEY
static void pair_key_poll(void)
{
    static bool     s_pressed;
    static uint32_t s_change_ms;

    bool     raw = !sdk_gpio_read(BRIDGE_PIN_PAIR_KEY_PORT, BRIDGE_PIN_PAIR_KEY_NUM); /* 低有效 */
    uint32_t now = sdk_millis();

    if (raw == s_pressed) {
        return;
    }
    if ((uint32_t)(now - s_change_ms) < BRIDGE_PAIR_KEY_DEBOUNCE_MS) {
        return;     /* 抖动 */
    }
    s_change_ms = now;
    s_pressed   = raw;

    if (raw) {
        /* 按下：Dongle 侧进入 2.4G 配对窗口，等待键盘接入 */
        int rc = bridge_mode_request((uint8_t)MODE_2G4_PAIR, true);
        LOG_I(BRIDGE_MOD_PORT, "pair key -> 2G4_PAIR rc=%d", rc);
    }
}
#endif

/* ================== 复位前阶段面包屑（看门狗复位排障，临时） ==================
 * 目的：定位"BLE 连接后自重启"的**具体停摆阶段**。复位源已坐实为看门狗超时
 * （R8_RESET_STATUS 低 3 位 = 0x02），但不知主循环停在哪一步 >400ms 未喂狗。
 * 做法：主循环/睡眠各关键点写入 g_bridge_dbg_stage；该变量放在链接脚本的
 * .dbg_retain 段（.bss 之后、栈 0x20007E00 之前），startup_CH583.S 只清
 * _sbss.._ebss → 看门狗复位后其值**留存**。为避免开机后主循环把它覆盖掉，
 * bridge_ch58x_init() 最早处先把它捕获进 s_bridge_dbg_stage_prev（普通 .bss）。
 * 读取口径：CMD_HID_DIAG 应答 out[12]=prev（复位前最后阶段）、out[13]=now（当前）。
 * 冷启动时 g_bridge_dbg_stage 为随机值，仅"看门狗复位后"读数有意义。 */
volatile uint8_t g_bridge_dbg_stage __attribute__((section(".dbg_retain")));
static uint8_t   s_bridge_dbg_stage_prev;

uint8_t bridge_dbg_stage_prev(void) { return s_bridge_dbg_stage_prev; }
uint8_t bridge_dbg_stage_now(void)  { return g_bridge_dbg_stage; }

/* 阶段标记（见 CMD_HID_DIAG 排障文档）：0x1x = 主循环，0x2x = 深睡，0x3x = 浅睡 */
#define BRIDGE_DBG(st)   (g_bridge_dbg_stage = (uint8_t)(st))

/* 供其它 port 文件（GAP 回调 / sdk_ble_on_connect 等）打点用：
 * 连接事件由协议栈在 sdk_tmos_process() 内部派发，其回调链会跨多个 .c 文件，
 * 单靠主循环的 0x1x 无法区分「卡在我方回调」还是「卡在闭源协议栈」。
 * 约定：0x4x = GAP 状态回调，0x5x = sdk_ble_on_connect，0x6x = HID 任务事件。 */
void bridge_dbg_mark(uint8_t st) { g_bridge_dbg_stage = st; }

/* ============================ 主循环 ============================ */

void bridge_ch58x_init(void)
{
    s_bridge_dbg_stage_prev = g_bridge_dbg_stage;   /* 捕获复位前最后阶段（须在覆盖之前） */
    g_bridge_dbg_stage      = 0x01u;                /* 本次启动：初始化中 */
    /* 射频/协议栈基础初始化：CH58x 的 RF/BB 初始化是 BLE 与厂商 2.4G 用例
     * 共同的前提，且 USB 必须在协议栈之后初始化，故此处无条件先做（幂等）。 */
    if (sdk_ble_stack_init() != BRIDGE_OK) {
        LOG_E(BRIDGE_MOD_PORT, "rf/ble stack init failed");
    }
    /* sdk_ble_stack_init() 内部的 HidEmu_Init() 会顺带开启 BLE 广播；本工程中广播
     * 只应由 BLE 模式（bridge_mode → port_radio_connect_profile/pair_start）按需开启。
     * 此处立即撤下：否则非 BLE 模式（尤其恒为 2.4G 的 Dongle）下 BLE 广播会与厂商
     * 2.4G 争用同一射频，导致 2.4G 收发（含配对）失败。 */
    (void)sdk_ble_deinit();

#if BRIDGE_BOARD_HAS_USB
    if (sdk_usb_init() != BRIDGE_OK) {
        LOG_E(BRIDGE_MOD_PORT, "usb init failed");
    }
#endif

    bridge_app_init();

    /* 看门狗：core/射频/串口全部就绪后启用（避免初始化阶段的正常长耗时被误复位），
     * 之后由 bridge_ch58x_loop() 每轮喂狗。 */
    sdk_wdog_init(BRIDGE_WDOG_TIMEOUT_MS);
}

void bridge_ch58x_loop(void)
{
    BRIDGE_DBG(0x10);
    sdk_wdog_feed();        /* 看门狗：主循环每轮喂狗（400ms 窗口） */
    BRIDGE_DBG(0x11);       /* 即将进入协议栈事件处理（潜在长阻塞点） */
    sdk_tmos_process();     /* BLE 协议栈事件（含连接/配对回调） */
    sdk_ble_notify_poll();  /* 上一轮 notify 失败帧的延迟重发（TMOS 已释放缓冲） */
    BRIDGE_DBG(0x12);       /* 协议栈事件处理已返回 */

#if BRIDGE_BOARD_HAS_PAIR_KEY
    pair_key_poll();
    BRIDGE_DBG(0x14);
#endif

    /* 低延迟：不完全依赖 TMOS 事件驱动（921600 下单帧占线仅 174µs，需及时排空 FIFO） */
    BRIDGE_DBG(0x15);       /* 即将进入 app poll（含唤醒→模式跃迁） */
    bridge_app_poll();
    BRIDGE_DBG(0x16);       /* app poll 已返回 */
}

bool bridge_ch58x_can_sleep(void)
{
    if (bridge_test_is_active()) {
        return false;       /* SRRC 定频发射期间禁止休眠 */
    }
    /* 睡眠策略：MANUAL 下未经许可则不进睡（接收器恒供电，正常不会进 MODE_SLEEP） */
    if (!bridge_mode_sleep_permitted()) {
        return false;
    }
    /* 仅在 core 已判定进入 MODE_SLEEP（射频已关闭、无需维持连接事件）时休眠，
     * 避免在维持 BLE 连接时因休眠窗口超过连接间隔而掉线。 */
    if (bridge_mode_get() != MODE_SLEEP) {
        return false;
    }
    return true;
}

/* 统一进睡出口 */
static void port_sleep_enter(uint32_t ms)
{
    sdk_sleep(ms);
}

void bridge_ch58x_sleep(void)
{
    BRIDGE_DBG(0x20);           /* 深睡入口 */
    sdk_wdog_suspend();         /* 睡眠 1s > 看门狗周期（约 557ms 上限）：先停复位使能 */
    BRIDGE_DBG(0x21);
    port_sleep_enter(1000u);    /* 至少 1s 后唤醒 */
    BRIDGE_DBG(0x22);           /* 深睡唤醒返回 */
    sdk_wdog_resume();          /* 唤醒后重挂并喂狗 */
    BRIDGE_DBG(0x23);
}

/* 浅睡（IDLE，保持链路）：接收器由 USB 总线常供电且 USB 需持续服务，
 * 浅睡会停 CPU 时钟导致 USB 掉线，故一律不进浅睡。 */
bool bridge_ch58x_shallow_ok(void)
{
    return false;
}

void bridge_ch58x_idle(void)
{
    if (bridge_ch58x_can_sleep()) {
        BRIDGE_DBG(0x1F);
        bridge_ch58x_sleep();                          /* 深睡：MODE_SLEEP，1s 窗口 */
    } else if (bridge_ch58x_shallow_ok()) {
        BRIDGE_DBG(0x30);
        port_sleep_enter(BRIDGE_SHALLOW_SLEEP_MS);     /* 浅睡：保持链路 */
        BRIDGE_DBG(0x31);
    }
}

/* ============================ 芯片入口（bridge_chip.h） ============================
 * app/main.c 只依赖这两个函数，不引用任何 CH58x 专有符号。 */

void bridge_chip_boot(void)
{
    sdk_sys_init();              /* 系统时钟等基础初始化（必须最先执行） */
    sdk_capture_reset_cause();   /* 抓取复位源（R8_RESET_STATUS），供 CMD_HID_DIAG 上报 */
    bridge_ch58x_init();         /* 射频/协议栈 + USB(接收器) + core 初始化 */
}

void bridge_chip_poll(void)
{
    bridge_ch58x_loop();
    sdk_usb_poll();              /* USB 远程唤醒：重枚举完成后补发唤醒前的按键（模组侧空实现） */
    bridge_ch58x_idle();
}

