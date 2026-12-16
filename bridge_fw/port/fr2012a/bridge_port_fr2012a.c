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
#include "bridge_ringbuf.h"
#include "bridge_log.h"
#include "bridge_types.h"
#include "bridge_mode.h"
#include "bridge_proto.h"
#include "bridge_app.h"
#include "bridge_board.h"
#include "bridge_gatt_fr2012a.h"
#include "bridge_test.h"
#include "bridge_ota.h"
#include "bridge_uart.h"

#define BRIDGE_MOD_PORT "port"

/* ============================ UART0 数据面 ============================ */

static uint8_t          s_tx_buf[BRIDGE_TX_RING_SIZE];
static bridge_ringbuf_t s_tx;

/* 初始化数据 TX 软件环；baudrate 单位 bps，键盘配置 UART0 的 8N1/RX IRQ，
 * 接收器忽略波特率，其 UART 抽象映射到 USB raw 通路；无返回值。 */
void port_uart_init(uint32_t baudrate)
{
    bridge_ringbuf_init(&s_tx, s_tx_buf, (uint16_t)sizeof(s_tx_buf));
#if !BRIDGE_BOARD_IS_DONGLE
    sdk_data_uart_mux(BRIDGE_PIN_UART_RX_PORT, BRIDGE_PIN_UART_RX_NUM,
                      BRIDGE_PIN_UART_TX_PORT, BRIDGE_PIN_UART_TX_NUM);
    sdk_data_uart_init(baudrate);
    LOG_I(BRIDGE_MOD_PORT, "uart0 %.0lu 8N1 (rx=%c%u tx=%c%u)",
          (unsigned long)baudrate,
          BRIDGE_PIN_UART_RX_PORT, BRIDGE_PIN_UART_RX_NUM,
          BRIDGE_PIN_UART_TX_PORT, BRIDGE_PIN_UART_TX_NUM);
#else
    (void)baudrate;
    LOG_I(BRIDGE_MOD_PORT, "uart0 disabled (dongle uses usb path)");
#endif
}

/* 主循环推进 TX：先窥环尾，SDK 成功入 FIFO 后才 pop，失败保留字节待下次重试。
 * 无参数/返回，每轮最多提交 64 字节；SDK 单字节最多轮询 200000 次，
 * 是有限等待而非完全不阻塞，也不保证线上发送完成；接收器无操作。 */
static void port_uart_tx_drain(void)
{
#if !BRIDGE_BOARD_IS_DONGLE
    uint8_t guard = 64u;
    uint8_t b;

    while ((bridge_ringbuf_count(&s_tx) > 0u) && (guard-- > 0u)) {
        b = s_tx.buf[s_tx.tail];
        if (!sdk_data_uart_write_byte(b)) {
            break;
        }
        (void)bridge_ringbuf_pop(&s_tx, &b);
    }
#endif
}

/* 提交 data 的 len 字节，无返回值；空输入忽略。键盘复制入软件环，满环丢尾部；
 * 接收器提交 USB EP4 异步队列，失败只记日志，不表示对端已收到。 */
void port_uart_write(const uint8_t *data, uint16_t len)
{
    if (data == 0 || len == 0u) {
        return;
    }
#if BRIDGE_BOARD_IS_DONGLE
    int rc = bridge_usb_fr2012a_write(data, len);
    if (rc != BRIDGE_OK) {
        LOG_W(BRIDGE_MOD_PORT, "usb raw tx failed rc=%d", rc);
    }
#else
    uint16_t n = bridge_ringbuf_write(&s_tx, data, len);
    if (n < len) {
        LOG_W(BRIDGE_MOD_PORT, "tx ring full, drop %u/%u",
              (unsigned)(len - n), len);
    }
#endif
}

/* 无参数；键盘软件环或硬件 TX 未空返回 true；接收器查询 USB EP4，
 * 其总线不可用、队列有数据或 FIFO 在飞也视为忙，不涵盖其它 USB 端点。 */
bool port_uart_tx_busy(void)
{
#if BRIDGE_BOARD_IS_DONGLE
    return bridge_usb_fr2012a_tx_busy();
#else
    return (bridge_ringbuf_count(&s_tx) > 0u) || !sdk_data_uart_tx_empty();
#endif
}

/* 无参数/返回；键盘最多 200 轮推进并各等待 1ms，另有 SDK 写 FIFO 有限等待，
 * 接收器交 USB flush（最多 100ms）；超时不清队列，返回不保证发送完成。 */
void port_uart_tx_flush(void)
{
#if BRIDGE_BOARD_IS_DONGLE
    bridge_usb_fr2012a_tx_flush();
#else
    for (uint8_t i = 0u; i < 200u; i++) {
        port_uart_tx_drain();
        if (!port_uart_tx_busy()) {
            return;
        }
        sdk_delay_ms(1u);
    }
#endif
}

/* en 控制键盘 UART RX 中断及 UART0 NVIC 通道；接收器忽略，不影响 USB IRQ。
 * 无返回值，不承担 TX 排空。 */
void port_uart_irq_enable(bool en)
{
#if !BRIDGE_BOARD_IS_DONGLE
    sdk_data_uart_irq_enable(en);
#else
    (void)en;
#endif
}

/* ============================ 时间 ============================ */

/* 无参数；返回 SDK 累计毫秒数，uint32_t 自然回绕。 */
uint32_t port_millis(void)
{
    return sdk_millis();
}

/* 忙等 ms 毫秒，无返回值；长延时会阻塞主循环的 BLE/USB 服务。 */
void port_delay_ms(uint32_t ms)
{
    sdk_delay_ms(ms);
}

/* ============================ NV（4KB 扇区读-改-写） ============================
 * Flash 偏移 0x7A000 的单扇区划为 64 槽，每槽 64B；共享暂存区由主循环串行使用。
 * 写入保留其它槽及当前槽未覆盖字节，但整扇区擦后重写，不具备掉电原子性。 */

#define NV_BASE        0x7A000u
#define NV_SECTOR_SIZE 0x1000u
#define NV_SLOT_SIZE   64u
#define NV_SLOT_MAX    (NV_SECTOR_SIZE / NV_SLOT_SIZE)

static uint8_t s_nv_sector[NV_SECTOR_SIZE] __attribute__((aligned(4)));

/* id 为已校验的槽索引 0..63；返回槽首相对 Flash 基址的字节偏移。 */
static uint32_t nv_addr(uint16_t id)
{
    return NV_BASE + ((uint32_t)id * NV_SLOT_SIZE);
}

/* 从 id 槽起始处读取 len 字节到 buf（非空，len<=64B，id<64）。
 * 返回 OK、PARAM 或 IO；零长度未在本层拒绝，由 SDK 返回 IO。 */
int port_nv_read(uint16_t id, void *buf, uint16_t len)
{
    if (buf == 0 || len > NV_SLOT_SIZE || id >= NV_SLOT_MAX) {
        return BRIDGE_ERR_PARAM;
    }
    return (sdk_flash_read(nv_addr(id), buf, len) == 0) ? BRIDGE_OK
                                                        : BRIDGE_ERR_IO;
}

/* 将 buf 的 len 字节覆盖 id 槽起始处（非空，len<=64B，id<64），
 * 同步读整扇区、修改、擦除、重写；返回 OK/PARAM/IO，失败或掉电可能损坏整个扇区。
 * len=0 仍执行整扇区读擦写，无独立槽提交或掉电恢复保证。 */
int port_nv_write(uint16_t id, const void *buf, uint16_t len)
{
    uint16_t off;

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
    return BRIDGE_OK;
}

/* ============================ 日志（UART2/UART0 TX，按板选择） ============================ */

/* 同步输出 s 的 len 字节，首次调用按板级选择初始化调试 UART；无返回值。
 * 空输入忽略；不经过数据 TX 环，日志发送会占用调用者执行时间。 */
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

/* 无参数/返回；接收器初始化低电平状态灯、上拉配对键；
 * 键盘初始化低电平 WAKE 输出、上拉 nRESET 输入，具体引脚由板级宏给出。 */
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

/* active 直接作为键盘侧 WAKE 输出电平；接收器忽略，无返回值。 */
void port_gpio_set_wake(bool active)
{
#if !BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_WAKE_PORT, BRIDGE_PIN_WAKE_NUM, active);
#else
    (void)active;
#endif
}

/* connected 直接作为接收器状态灯输出电平；键盘侧忽略，无返回值。 */
void port_gpio_set_link(bool connected)
{
#if BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, connected);
#else
    (void)connected;
#endif
}

/* ============================ 射频 ============================
 * BLE 与 2G4 统一走 BLE 栈；2G4 是私有 GATT 桥链路，不是 raw RF。
 * 下列 mode 为 BRIDGE_RADIO_BLE/BRIDGE_RADIO_2G4，异步提交成功不等于对端完成。 */

/* 校验 mode 并请求异步广播/扫描启动；返回 BLE start 结果或 PARAM。 */
int port_radio_init(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_start(mode);
}

/* 校验 mode 后停止当前 BLE 业务并发起异步断链，不清绑定；返回 OK/PARAM。 */
int port_radio_deinit(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_stop();
    return BRIDGE_OK;
}

/* 发送 payload 的 len 字节 HID 数据（不含 Report ID）；按当前 BLE 状态选 HOGP
 * 或私有 F0/00 封包。mode 非法返回 PARAM，否则透传 BLE 提交结果。 */
int port_radio_send(uint8_t mode, const uint8_t *payload, uint8_t len)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_send(payload, len);
}

/* mode 非法返回 false，否则查询当前 BLE 活动连接；true 不保证私有订阅就绪。 */
bool port_radio_is_connected(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return false;
    }
    return bridge_fr_ble_is_connected();
}

/* mode 被忽略；返回固定桥协议版本 1，不进行模式或链路有效性检查。 */
uint8_t port_radio_protocol_ver(uint8_t mode)
{
    (void)mode;
    return 1u;
}

/* mode 合法时请求重启当前 BLE 业务进入配对窗口，不清已有绑定；
 * 返回 OK/PARAM，配对成功或失败由后续事件上报。 */
int port_radio_pair_start(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_pair_start();
    return BRIDGE_OK;
}

/* 结束 mode 对应的配对窗口并恢复原启动状态；模式不匹配无操作，
 * 不清绑定，返回 BLE 层 OK/PARAM。 */
int port_radio_pair_stop(uint8_t mode)
{
    return bridge_fr_ble_pair_stop(mode);
}

/* 校验 mode 后重新请求广播/扫描以恢复可发现性，不清绑定；返回 start 结果/PARAM。 */
int port_radio_adv_resume(uint8_t mode)
{
    if ((mode != BRIDGE_RADIO_BLE) && (mode != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_start(mode);
}

/* profile 为 1..4 身份槽；BLE 模组切槽重连，2G4 请求启动私有链路。
 * 返回 BLE 层 OK/PARAM/UNSUPPORTED，接收器不支持 BLE 主机槽。 */
int port_radio_connect_profile(uint8_t mode, uint8_t profile)
{
    return bridge_fr_ble_connect_profile(mode, profile);
}

/* profile 为 1..4 或 FF（全部）；BLE 删除身份/密钥，2G4 清私有对端非共享密钥
 * 并重启；返回 BLE 层结果（含 NV 结果、PARAM/IO/UNSUPPORTED）。 */
int port_radio_unpair(uint8_t mode, uint8_t profile)
{
    return bridge_fr_ble_unpair_profile(mode, profile);
}

/* ms 为非零整数毫秒；请求 BLE 连接间隔，BLE 层换算并限制硬件范围，
 * 未连接时保存供后续协商。返回 OK/PARAM，不保证对端接受或按该周期交付。 */
int port_radio_set_report_period_ms(uint8_t mode, uint16_t ms)
{
    if ((mode != BRIDGE_RADIO_BLE) && (mode != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }
    if (ms == 0u) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_set_interval_ms(ms);
}

/* 直接转交 BLE 射频诊断：out 至少 24B，out_len 输出字节数 24；
 * 多字节字段小端，计数表示提交而非空中完成；返回 OK/PARAM。 */
int port_radio_diag(uint8_t *out, uint8_t *out_len)
{
    return bridge_fr_ble_radio_diag(out, out_len);
}

/* 直接转交 BLE HID 诊断：out 至少 32B，out_len 输出字节数 32，
 * 含注册/通知失败/断链计数；返回 OK/PARAM。 */
int port_hid_diag(uint8_t *out, uint8_t *out_len)
{
    return bridge_fr_ble_hid_diag(out, out_len);
}

/* out 至少 5B：前四字节为身份与 SDK 密钥均有效的槽标志，末字节为最近槽
 * 1..4（0 表示无有效最近槽）；直接返回 BLE 层 OK/PARAM/UNSUPPORTED。 */
int port_ble_slots(uint8_t out[5])
{
    return bridge_fr_ble_slots(out);
}

/* kind 为 USB/BLE 隧道类型，payload 非空，len 为 1..对应隧道上限的字节数；
 * 封装 [F0][TUNNEL][kind][载荷]，返回 PARAM 或 BLE control_send 提交结果。 */
int port_tunnel_send(uint8_t kind, const uint8_t *payload, uint8_t len)
{
    uint8_t frame[BRIDGE_GATT_PAYLOAD_MAX];
    uint8_t cap = kind == BRIDGE_TUNNEL_USB ? BRIDGE_TUNNEL_USB_LEN : BRIDGE_TUNNEL_BLE_LEN;

    if ((kind != BRIDGE_TUNNEL_USB && kind != BRIDGE_TUNNEL_BLE) ||
        payload == 0 || len == 0u || len > cap) {
        return BRIDGE_ERR_PARAM;
    }
    frame[0] = BRIDGE_FR_CONTROL_MAGIC;
    frame[1] = BRIDGE_RADIO_PKT_TUNNEL;
    frame[2] = kind;
    memcpy(&frame[3], payload, len);
    return bridge_fr_ble_control_send(frame, (uint8_t)(len + 3u));
}

/* target 指定 USB/BLE 名称，name 为不要求 NUL 的字节串，len 单位 B。
 * 接收器仅支持 USB（返回底层结果并请求重枚举），键盘仅支持 BLE（更新后返回 OK，
 * 空输入由 BLE 层忽略）；其它目标返回 UNSUPPORTED，本层不写 NV。 */
int port_set_name(uint8_t target, const uint8_t *name, uint8_t len)
{
#if BRIDGE_BOARD_IS_DONGLE
    if (target == BRIDGE_NAME_TARGET_USB) {
        /* 立即替换产品名字符串描述符并重新枚举 */
        return bridge_usb_fr2012a_set_name(name, len);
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

/* vid/pid 为 16 位 USB 标识；接收器转交描述符修改及重枚举请求，返回 OK/PARAM，
 * 键盘返回 UNSUPPORTED 由 core 中继；本层不写 NV，不等待枚举完成。 */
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

/* 无参数；返回编译期板级角色是否为接收器。 */
bool port_is_dongle(void)
{
    return BRIDGE_BOARD_IS_DONGLE != 0;
}

/* 键盘将 frame 的 len 字节配置帧加 [F0][CFG] 头提交私有 GATT，
 * 非空且 1<=len<=GATT 上限-2；返回 PARAM 或 BLE 提交结果。
 * 接收器无条件返回 UNSUPPORTED，不校验输入。 */
int port_radio_cfg_send(const uint8_t *frame, uint8_t len)
{
#if BRIDGE_BOARD_IS_DONGLE
    return BRIDGE_ERR_UNSUPPORTED;
#else
    uint8_t packet[BRIDGE_GATT_PAYLOAD_MAX];
    if (frame == 0 || len == 0u || len > BRIDGE_GATT_PAYLOAD_MAX - 2u) {
        return BRIDGE_ERR_PARAM;
    }
    packet[0] = BRIDGE_FR_CONTROL_MAGIC;
    packet[1] = BRIDGE_RADIO_PKT_CFG;
    memcpy(&packet[2], frame, len);
    return bridge_fr_ble_control_send(packet, (uint8_t)(len + 2u));
#endif
}

/* 将 SDK 芯片地址读到 mac（至少 6B）；返回 OK/IO，空指针也归 IO。
 * SDK 的未烧录回退地址不保证设备唯一性。 */
int port_chip_get_mac(uint8_t mac[6])
{
    return (sdk_mac_get(mac) == 0) ? BRIDGE_OK : BRIDGE_ERR_IO;
}

/* 转交 SRRC 测试：mode=0 退出、1 单载波连续发射，channel=0..39 对应
 * 2402+2*channel MHz，power=0..3 对应 0/3/4/6dBm；返回 SDK 的桥错误码。
 * 调用方先停止 BLE 业务并在退出后恢复，本函数不负责模式切换。 */
int port_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power)
{
    return sdk_radio_test_mode(mode, channel, power);
}

#include "boot_common.h"

/* ============================ 独立 BOOT 暂存升级 ============================ */

/* total_len 为固件总字节数；交独立 BOOT 管理暂存区及升级状态，
 * 不直接覆盖运行 APP，返回 fr_boot_begin 的 OK/错误码。 */
int port_fw_begin(uint32_t total_len)
{
    return fr_boot_begin(total_len);
}

/* offset 为镜像内字节偏移，d 为数据，len 单位 B；由独立 BOOT 按顺序、
 * 字对齐契约写暂存区，返回 fr_boot_write 的 OK/错误码，不与 NV 扇区缓冲共用。 */
int port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len)
{
    return fr_boot_write(offset, d, len);
}

/* crc 为预期 16 位镜像校验值；独立 BOOT 校验并持久化 READY 成功后才复位，
 * 后续由 BOOT 复制至 APP；失败保持运行，无返回值，错误不向调用者透传。 */
void port_fw_finish(uint16_t crc)
{
    if (fr_boot_finish(crc) == BRIDGE_OK) {
        sdk_reset();
    }
}

/* 无参数/返回；请求独立 BOOT 放弃未提交升级并忽略其结果，
 * 已持久化 READY 的升级不能由 abort 撤销。 */
void port_fw_abort(void)
{
    (void)fr_boot_abort();
}

/* ============================ 电源 / 系统 ============================ */

/* 无参数；固定返回 false，本端口不检测 VBUS，键盘由 SK32 检测。
 * 该值不代表私有链路上主机是否唤醒，后者由 host_power 下行维护。 */
bool port_vbus_present(void)
{
    return false;   /* 同 CH58x：VBUS 由 SK32 检测 */
}

/* 无参数/返回；SDK 请求 BOOT 恢复模式，成功后复位，失败继续运行。 */
void port_enter_bootloader(void)
{
    sdk_enter_bootloader();
}

/* 无参数；请求 SDK 系统复位，正常不返回。 */
void port_reset(void)
{
    sdk_reset();
}

/* led_state 为主机 LED 位图，本地忽略，无返回值；键盘灯交 SK32 驱动，
 * 接收器连接状态灯不由此位图控制。 */
void port_on_leds(uint8_t led_state)
{
    (void)led_state;
}

/* ============================ 芯片入口 ============================ */

/* 无参数/返回；主循环依次推进 UART TX、BLE、接收器 USB 与 core，不在 ISR 调用。
 * 仅 MODE_SLEEP 或 core 允许浅睡，且非 BLE/2G4 配对、TX 不忙、
 * UART RX 间隔至少 BRIDGE_RX_HOLD_AWAKE_MS 毫秒、无 OTA 且无射频测试时，
 * 才向 SDK 放行睡眠；SDK 仍检查硬件 UART/时基等条件，接收器仅 CPU WFI。
 * BLE 上抛在协议栈任务回调执行，USB OUT ISR 仅接收/入队，业务由此主循环推进。 */
void bridge_chip_poll(void)
{
    port_uart_tx_drain();
    bridge_fr_ble_poll();
#if BRIDGE_BOARD_IS_DONGLE
    bridge_usb_fr2012a_poll();
#endif
    bridge_app_poll();
    sdk_sleep_poll((bridge_mode_get() == MODE_SLEEP || bridge_mode_shallow_permitted()) &&
                   bridge_mode_get() != MODE_BLE_PAIR && bridge_mode_get() != MODE_2G4_PAIR &&
                   !port_uart_tx_busy() &&
                   bridge_uart_rx_gap_ms() >= BRIDGE_RX_HOLD_AWAKE_MS &&
                   !bridge_ota_active() && !bridge_test_is_active());
}

/* ============================ BLE 层 → core 上抛 ============================ */

static bool s_radio_connected;

/* BLE 任务上下文以 on 更新上抛连接状态缓存；无返回值，不发事件或控制 GPIO。 */
void bridge_fr2012a_set_connected(bool on)
{
    s_radio_connected = on;
}

/* 无参数；返回 BLE 适配层维护的连接状态缓存，不重新查询 SDK 连接索引。 */
bool bridge_fr2012a_connected(void)
{
    return s_radio_connected;
}

/* BLE 任务回调上抛 evt（BRIDGE_RADIO_EVT_*），仅接受连接、配对成功、
 * 断链、配对失败四类并同步交 core 模式状态机；其它值忽略，无返回值。 */
void bridge_fr2012a_radio_evt(uint8_t evt)
{
    if ((evt != BRIDGE_RADIO_EVT_CONNECTED) && (evt != BRIDGE_RADIO_EVT_PAIRED) &&
        (evt != BRIDGE_RADIO_EVT_DISCONNECTED) && (evt != BRIDGE_RADIO_EVT_PAIR_FAILED)) {
        return;
    }
    /* core 的模式状态机负责防卡键（断链先 release_all）与 EVT_STATE 上报 */
    bridge_mode_on_radio_event(evt);
}

/* BLE 任务回调处理 payload 的 len 字节 HID 数据，空输入忽略，无返回值。
 * 接收器复制提交 USB HID 队列，失败记日志；键盘只接受 1B Output LED 位图，
 * 同步生成回 SK32 的 LED 事件，其它长度不处理。 */
void bridge_fr2012a_hid_in(const uint8_t *payload, uint8_t len)
{
    if (payload == 0 || len == 0u) {
        return;
    }

#if BRIDGE_BOARD_IS_DONGLE
    if (bridge_usb_fr2012a_send(payload, len) != BRIDGE_OK) {
        LOG_W(BRIDGE_MOD_PORT, "usb hid send failed len=%u", len);
    }
#else
    if (len == 1u) {
        bridge_evt_leds(payload[0]);
        port_on_leds(payload[0]);
    }
#endif
}

/* BLE 私有 GATT 任务回调分流 payload 的 len 字节，空输入忽略，无返回值。
 * [F0][00][HID] 仅接收器转 USB；[F0][CFG][命令][参数] 仅接收器同步应用远端配置；
 * [F0][TUNNEL][kind][载荷] 校验类型及长度，接收器 USB 类型送 EP3，余者上抛隧道事件。
 * 上述识别分支均返回，不再按旧帧解释；未知/未带头数据在接收器按旧 HID 转发，
 * 键盘兼容旧下行 [01][leds] 与 [02][host_power]，后者非零表示主机唤醒。
 * 此入口不应移至 ISR：会调用 core 状态机、配置应用与 USB 队列提交。 */
void bridge_fr2012a_link_rx(const uint8_t *payload, uint8_t len)
{
    if (payload == 0 || len == 0u) {
        return;
    }

    if (len >= 3u && payload[0] == BRIDGE_FR_CONTROL_MAGIC && payload[1] == 0u) {
#if BRIDGE_BOARD_IS_DONGLE
        bridge_fr2012a_hid_in(&payload[2], (uint8_t)(len - 2u));
#endif
        return;
    }
    if (len >= 3u && payload[0] == BRIDGE_FR_CONTROL_MAGIC &&
        (payload[1] == BRIDGE_RADIO_PKT_CFG || payload[1] == BRIDGE_RADIO_PKT_TUNNEL)) {
        if (payload[1] == BRIDGE_RADIO_PKT_TUNNEL) {
            uint8_t kind = payload[2];
            uint8_t size = (uint8_t)(len - 3u);
            if ((kind == BRIDGE_TUNNEL_USB || kind == BRIDGE_TUNNEL_BLE) &&
                size > 0u && size <= (kind == BRIDGE_TUNNEL_USB ? BRIDGE_TUNNEL_USB_LEN : BRIDGE_TUNNEL_BLE_LEN)) {
#if BRIDGE_BOARD_IS_DONGLE
                if (kind == BRIDGE_TUNNEL_USB) {
                    int rc = bridge_usb_fr2012a_tunnel_send(&payload[3], size);
                    if (rc != BRIDGE_OK) {
                        LOG_W(BRIDGE_MOD_PORT, "usb tunnel failed rc=%d", rc);
                    }
                } else
#endif
                {
                    bridge_evt_tunnel(kind, &payload[3], size);
                }
            }
        }
#if BRIDGE_BOARD_IS_DONGLE
        else if (payload[1] == BRIDGE_RADIO_PKT_CFG) {
            int rc = bridge_proto_apply_remote(payload[2], &payload[3],
                                                (uint8_t)(len - 3u));
            if (rc != BRIDGE_OK) {
                LOG_W(BRIDGE_MOD_PORT, "remote config failed rc=%d", rc);
            }
        }
#endif
        return;
    }
#if BRIDGE_BOARD_IS_DONGLE
    bridge_fr2012a_hid_in(payload, len);
#else
    if ((len == 2u) && (payload[0] == 0x01u)) {
        bridge_fr2012a_hid_in(&payload[1], 1u);
    } else if ((len == 2u) && (payload[0] == 0x02u)) {
        bridge_mode_set_host_awake(payload[1] != 0u);
    }
#endif
}

