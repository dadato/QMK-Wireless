/**
  ******************************************************************************
  * @file    bridge_port_fr2012a.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 芯片适配层：实现 hal/bridge_port.h 的全部端口接口，
  *          并承担 BLE 层到 core 的事件桥与桥链路帧解析。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的 USB 接收器端口层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

/* 本文件不含任何 SDK 头：硬件原语全部经 bridge_fr2012a_sdk.h，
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

/* ------------------------------ 时间 ------------------------------ */

/**
  * @fn      port_millis
  * @brief   读取系统毫秒计数（实现 hal/bridge_port.h）。
  * @param   None
  * @retval  上电以来的毫秒数
  */
uint32_t port_millis(void)
{
    return sdk_millis();
}

/**
  * @fn      port_delay_ms
  * @brief   阻塞延时指定毫秒数。
  * @param   ms: 延时毫秒数
  * @retval  None
  */
void port_delay_ms(uint32_t ms)
{
    sdk_delay_ms(ms);
}

/* ------------------------------ NV（4KB 扇区读-改-写） ------------------------------ */

#define NV_BASE        0x7A000u
#define NV_SECTOR_SIZE 0x1000u
#define NV_SLOT_SIZE   64u
#define NV_SLOT_MAX    (NV_SECTOR_SIZE / NV_SLOT_SIZE)

/* NV 扇区影子缓冲：读-改-写时整扇区驻留 RAM，避免逐槽位擦写 */
static uint8_t s_nv_sector[NV_SECTOR_SIZE] __attribute__((aligned(4)));

/**
  * @fn      nv_addr
  * @brief   把 NV 槽位号换算为 Flash 绝对地址。
  * @param   id: 槽位号（0 ~ NV_SLOT_MAX-1）
  * @retval  该槽位在 NV 扇区内的绝对地址
  */
static uint32_t nv_addr(uint16_t id)
{
    return NV_BASE + ((uint32_t)id * NV_SLOT_SIZE);
}

/**
  * @fn      port_nv_read
  * @brief   从前 4KB 扇区读取一个 NV 槽位的数据。
  * @param   id: 槽位号
  * @param   buf: 接收缓冲
  * @param   len: 读取长度（不得超过单槽位 64 字节）
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM / BRIDGE_ERR_IO 表示失败
  */
int port_nv_read(uint16_t id, void *buf, uint16_t len)
{
    if (buf == 0 || len > NV_SLOT_SIZE || id >= NV_SLOT_MAX) {
        return BRIDGE_ERR_PARAM;
    }
    return (sdk_flash_read(nv_addr(id), buf, len) == 0) ? BRIDGE_OK
                                                        : BRIDGE_ERR_IO;
}

/**
  * @fn      port_nv_write
  * @brief   写一个 NV 槽位：整扇区读入影子缓冲、改槽位、擦除并回写，最后逐槽校验。
  * @param   id: 槽位号
  * @param   buf: 数据源
  * @param   len: 写入长度（不得超过单槽位 64 字节）
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM / BRIDGE_ERR_IO 表示失败
  */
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

/* ------------------------------ 日志（UART2/UART0 TX，按板选择） ------------------------------ */

/**
  * @fn      port_log_write
  * @brief   输出一段日志文本，首次调用时惰性初始化调试串口。
  * @param   s: 文本指针
  * @param   len: 文本长度（字节）
  * @retval  None
  */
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

/* ------------------------------ GPIO ------------------------------ */

/**
  * @fn      port_gpio_init
  * @brief   按板型初始化板级 GPIO：接收器配置状态 LED 输出与配对按键上拉输入，
  *          键盘侧配置唤醒输出与复位检测输入。
  * @param   None
  * @retval  None
  */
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

/**
  * @fn      port_gpio_set_wake
  * @brief   设置唤醒引脚电平（键盘侧有效，接收器侧为空实现）。
  * @param   active: true 输出高电平，false 输出低电平
  * @retval  None
  */
void port_gpio_set_wake(bool active)
{
#if !BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_WAKE_PORT, BRIDGE_PIN_WAKE_NUM, active);
#else
    (void)active;
#endif
}

/**
  * @fn      port_gpio_set_link
  * @brief   用一个 GPIO 指示无线链路状态（接收器：LED_STAT；键盘侧为空实现）。
  * @param   connected: true 表示已连接（点亮），false 表示未连接
  * @retval  None
  */
void port_gpio_set_link(bool connected)
{
#if BRIDGE_BOARD_IS_DONGLE
    sdk_gpio_write(BRIDGE_PIN_LED_STAT_PORT, BRIDGE_PIN_LED_STAT_NUM, connected);
#else
    (void)connected;
#endif
}

/* ------------------------------ 射频 ------------------------------ */

/**
  * @fn      port_radio_init
  * @brief   启动指定无线模式的射频链路。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @retval  BRIDGE_OK 表示启动成功，BRIDGE_ERR_PARAM 表示模式非法
  */
int port_radio_init(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_start(mode);
}

/**
  * @fn      port_radio_deinit
  * @brief   停止当前无线链路（两种模式共用同一条 BLE 链路）。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM 表示模式非法
  */
int port_radio_deinit(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_stop();
    return BRIDGE_OK;
}

/**
  * @fn      port_radio_send
  * @brief   通过无线链路发送一帧负载。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @param   payload: 负载指针
  * @param   len: 负载长度（字节）
  * @retval  BRIDGE_OK 表示已提交发送，其余为错误码
  */
int port_radio_send(uint8_t mode, const uint8_t *payload, uint8_t len)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    return bridge_fr_ble_send(payload, len);
}

/**
  * @fn      port_radio_is_connected
  * @brief   查询指定无线模式是否已建立连接。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @retval  true 表示已连接；模式非法时返回 false
  */
bool port_radio_is_connected(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return false;
    }
    return bridge_fr_ble_is_connected();
}

/**
  * @fn      port_radio_protocol_ver
  * @brief   返回本芯片支持的无线桥协议版本。
  * @param   mode: 无线模式（本实现与模式无关）
  * @retval  协议版本号，固定为 1
  */
uint8_t port_radio_protocol_ver(uint8_t mode)
{
    (void)mode;
    return 1u;
}

/**
  * @fn      port_radio_pair_start
  * @brief   启动配对窗口（BLE 适配层广播/扫描）。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM 表示模式非法
  */
int port_radio_pair_start(uint8_t mode)
{
    if (mode != BRIDGE_RADIO_BLE && mode != BRIDGE_RADIO_2G4) {
        return BRIDGE_ERR_PARAM;
    }
    bridge_fr_ble_pair_start();
    return BRIDGE_OK;
}

/**
  * @fn      port_radio_pair_stop
  * @brief   结束配对窗口（广播/扫描由模式事务统一停止，无需额外动作）。
  * @param   mode: 无线模式（本实现不使用）
  * @retval  固定返回 BRIDGE_OK
  */
int port_radio_pair_stop(uint8_t mode)
{
    (void)mode;
    /* 广播/扫描由模式事务统一停止，配对窗口结束无需额外动作 */
    return BRIDGE_OK;
}

/**
  * @fn      port_radio_adv_resume
  * @brief   恢复可发现性（重新广播/扫描以重建链路），不清除绑定信息。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM 表示模式非法
  */
int port_radio_adv_resume(uint8_t mode)
{
    if ((mode != BRIDGE_RADIO_BLE) && (mode != BRIDGE_RADIO_2G4)) {
        return BRIDGE_ERR_PARAM;
    }
    /* 两种模式都靠广播/扫描重建链路：恢复可发现性，但不清绑定 */
    return bridge_fr_ble_start(mode);
}

/**
  * @fn      port_radio_connect_profile
  * @brief   按 profile 建立连接（本芯片无多 profile 概念，直接返回成功）。
  * @param   mode: 无线模式（本实现不使用）
  * @param   profile: 目标 profile 编号（本实现不使用）
  * @retval  固定返回 BRIDGE_OK
  */
int port_radio_connect_profile(uint8_t mode, uint8_t profile)
{
    (void)mode;
    (void)profile;
    return BRIDGE_OK;
}

/**
  * @fn      port_radio_unpair
  * @brief   清除绑定关系（BLE 适配层删除绑定信息与对端服务表）。
  * @param   mode: 无线模式（本实现不使用）
  * @param   profile: 目标 profile 编号（本实现不使用）
  * @retval  BRIDGE_OK 表示已清除
  */
int port_radio_unpair(uint8_t mode, uint8_t profile)
{
    (void)mode;
    (void)profile;
    bridge_fr_ble_unpair();
    return BRIDGE_OK;
}

/**
  * @fn      port_radio_set_report_period_ms
  * @brief   把上报周期换算为 BLE 连接间隔并生效。
  * @param   mode: 无线模式，取值 BRIDGE_RADIO_BLE / BRIDGE_RADIO_2G4
  * @param   ms: 期望上报周期（毫秒，不可为 0）
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_PARAM 表示参数非法
  * @note    本芯片两种无线模式共用 BLE 链路：ms → 连接间隔（下限 7.5ms）。
  */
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

/**
  * @fn      port_radio_diag
  * @brief   射频诊断信息查询（本芯片未实现）。
  * @param   out: 输出缓冲
  * @param   out_len: 输出长度
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_radio_diag(uint8_t *out, uint8_t *out_len)
{
    (void)out;
    (void)out_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

/**
  * @fn      port_hid_diag
  * @brief   HID 通道诊断信息查询（本芯片未实现）。
  * @param   out: 输出缓冲
  * @param   out_len: 输出长度
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_hid_diag(uint8_t *out, uint8_t *out_len)
{
    (void)out;
    (void)out_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

/**
  * @fn      port_ble_slots
  * @brief   查询 BLE 连接槽位占用情况（本芯片未实现）。
  * @param   out: 5 字节输出缓冲
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_ble_slots(uint8_t out[5])
{
    (void)out;
    return BRIDGE_ERR_UNSUPPORTED;
}

/**
  * @fn      port_tunnel_send
  * @brief   把主机侧 VIA Raw HID 数据经私有桥链路透传给模组/键盘。
  * @param   kind: 隧道类型，接收器仅支持 BRIDGE_TUNNEL_USB
  * @param   payload: 负载指针
  * @param   len: 负载长度（字节）
  * @retval  BRIDGE_OK 表示已提交，BRIDGE_ERR_UNSUPPORTED 表示不支持
  * @note    USB→RAW 帧由接收器发起，模组再以 UART TYPE_RAW 透传给键盘主控。
  */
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

/**
  * @fn      port_set_name
  * @brief   设置对端可见的名称：接收器改写 USB 字符串描述符并重新枚举，
  *          键盘侧改名后重新广播。
  * @param   target: 名称目标，取值 BRIDGE_NAME_TARGET_*
  * @param   name: 名称数据
  * @param   len: 名称长度（字节）
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_UNSUPPORTED 表示目标不支持
  */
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

/**
  * @fn      port_set_usb_ids
  * @brief   改写 USB 设备的 VID/PID 并重新枚举（仅接收器支持）。
  * @param   vid: 厂商 ID
  * @param   pid: 产品 ID
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_UNSUPPORTED 表示键盘侧无 USB
  */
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

/**
  * @fn      port_is_dongle
  * @brief   查询当前固件是否为 USB 接收器角色。
  * @param   None
  * @retval  true 表示接收器（dongle），false 表示模组/键盘侧
  */
bool port_is_dongle(void)
{
    return BRIDGE_BOARD_IS_DONGLE != 0;
}

/**
  * @fn      port_chip_get_mac
  * @brief   读取本机 MAC 地址。
  * @param   mac: 输出缓冲，至少 6 字节
  * @retval  BRIDGE_OK 表示成功，BRIDGE_ERR_IO 表示读取失败
  */
int port_chip_get_mac(uint8_t mac[6])
{
    return (sdk_mac_get(mac) == 0) ? BRIDGE_OK : BRIDGE_ERR_IO;
}

/**
  * @fn      port_radio_test_mode
  * @brief   进入射频测试模式（本芯片未实现）。
  * @param   mode: 无线模式
  * @param   channel: 测试信道
  * @param   power: 发射功率档位
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_radio_test_mode(uint8_t mode, uint8_t channel, uint8_t power)
{
    (void)mode;
    (void)channel;
    (void)power;
    return BRIDGE_ERR_UNSUPPORTED;
}

/* ------------------------------ 固件升级（FR2012A v1 不支持） ------------------------------ */

/**
  * @fn      port_fw_begin
  * @brief   开始固件升级（本芯片 v1 不支持在线升级）。
  * @param   total_len: 镜像总长度
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_fw_begin(uint32_t total_len)
{
    (void)total_len;
    return BRIDGE_ERR_UNSUPPORTED;
}

/**
  * @fn      port_fw_write
  * @brief   写入固件数据块（本芯片 v1 不支持在线升级）。
  * @param   offset: 镜像内偏移
  * @param   d: 数据指针
  * @param   len: 数据长度（字节）
  * @retval  固定返回 BRIDGE_ERR_UNSUPPORTED
  */
int port_fw_write(uint32_t offset, const uint8_t *d, uint16_t len)
{
    (void)offset;
    (void)d;
    (void)len;
    return BRIDGE_ERR_UNSUPPORTED;
}

/**
  * @fn      port_fw_finish
  * @brief   结束固件升级并校验 CRC（本芯片 v1 不支持，空实现）。
  * @param   crc: 整包 CRC32
  * @retval  None
  */
void port_fw_finish(uint32_t crc)
{
    (void)crc;
}

/**
  * @fn      port_fw_abort
  * @brief   中止固件升级（本芯片 v1 不支持，空实现）。
  * @param   None
  * @retval  None
  */
void port_fw_abort(void)
{
}

/* ------------------------------ 电源 / 系统 ------------------------------ */

/**
  * @fn      port_vbus_present
  * @brief   查询 VBUS 是否在位。
  * @param   None
  * @retval  固定返回 false（与 CH58x 一致：VBUS 由 SK32 检测）
  */
bool port_vbus_present(void)
{
    return false;   /* 同 CH58x：VBUS 由 SK32 检测 */
}

/**
  * @fn      port_enter_bootloader
  * @brief   请求进入 BOOT 升级模式（当前等价于复位）。
  * @param   None
  * @retval  None
  */
void port_enter_bootloader(void)
{
    sdk_enter_bootloader();
}

/**
  * @fn      port_reset
  * @brief   执行整机复位。
  * @param   None
  * @retval  None
  */
void port_reset(void)
{
    sdk_reset();
}

/**
  * @fn      port_on_leds
  * @brief   处理主机下发的 LED 状态。
  * @param   led_state: LED 位图
  * @retval  None
  * @note    接收器 LED 在 port_gpio_set_link 处理，这里无需额外动作。
  */
void port_on_leds(uint8_t led_state)
{
    /* 接收器 LED 在 port_gpio_set_link 处理，这里无需额外动作 */
    (void)led_state;
}

/* ------------------------------ 芯片入口 ------------------------------ */

/**
  * @fn      bridge_chip_poll
  * @brief   主循环轮询入口：BLE 链路维护 → USB（接收器）→ core 应用层，并喂看门狗。
  * @param   None
  * @retval  None
  */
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

/* ------------------------------ BLE 层 → core 上抛 ------------------------------ */

/* 无线链路连接状态镜像：由 BLE 回调更新，port/core 侧只读 */
static bool s_radio_connected;

/**
  * @fn      bridge_fr2012a_set_connected
  * @brief   由 BLE 适配层更新无线链路连接状态镜像。
  * @param   on: true 表示已连接，false 表示已断开
  * @retval  None
  */
void bridge_fr2012a_set_connected(bool on)
{
    s_radio_connected = on;
}

/**
  * @fn      bridge_fr2012a_connected
  * @brief   查询无线链路连接状态镜像。
  * @param   None
  * @retval  true 表示当前已连接
  */
bool bridge_fr2012a_connected(void)
{
    return s_radio_connected;
}

/**
  * @fn      bridge_fr2012a_radio_evt
  * @brief   BLE 回调产生的射频事件出口：过滤合法事件码，接收器在断开时清理本地
  *          USB 报文缓存，随后转交 core 的模式管理模块。
  * @param   evt: 事件码，取值 BRIDGE_RADIO_EVT_*
  * @retval  None
  */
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

/* ------------------------------ 接收器配置命令（USB 名称 / VID / PID） ------------------------------ */

#if BRIDGE_BOARD_IS_DONGLE
#define FR_FRAME_COMMAND        0x22u
#define FR_CMD_USB_NAME         0x44u
#define FR_CMD_USB_IDS          0x45u
#define FR_CMD_USB_MANUFACTURER 0x4Fu

/* 一条配置命令（取自桥链路 COMMAND 帧的负载）：type/seq/len 与帧头对应，
 * payload 存放命令码 + 参数，长度上限为帧长减去帧头与 CRC。 */
typedef struct {
    uint8_t type;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[FR_FRAME_MAX - 10u];
} fr_command_t;

/* s_command：当前待执行命令；s_last_success：最近一次成功的命令（用于重传去重）；
 * s_command_pending/s_command_done：执行阶段标志；s_command_status：应答状态码。 */
static fr_command_t s_command;
static fr_command_t s_last_success;
static bool s_command_pending;
static bool s_command_done;
static bool s_last_success_valid;
static uint8_t s_command_status;

/**
  * @fn      fr_command_validate
  * @brief   校验配置命令负载的格式：长度自洽、名称仅可打印 ASCII 且非全空格、
  *          VID/PID 均非 0。
  * @param   data: 命令负载（首字节为命令码，次字节为参数长度）
  * @param   len: 命令负载长度（字节）
  * @retval  0 表示格式合法；2 表示参数错误状态码
  */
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

/**
  * @fn      bridge_fr2012a_command_poll
  * @brief   执行待处理的配置命令：去重、落盘 NV 配置、立即生效（重枚举），
  *          并把 ACK 送回桥链路。
  * @param   None
  * @retval  None
  * @note    完成后结果未进 FIFO 前仍占槽，重试只重发 ACK，不再写 Flash/重枚举。
  */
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

/**
  * @fn      bridge_fr2012a_hid_in
  * @brief   解析对端下发的桥链路帧：校验帧头/长度/CRC32 后按帧类型分发到
  *          配置命令、USB HID 上报、Raw HID 透传或对端状态日志。
  * @param   payload: 帧起始指针
  * @param   len: 帧总长度（字节）
  * @retval  None
  */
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

/**
  * @fn      bridge_fr2012a_link_rx
  * @brief   私有桥链路接收回调：接收器侧转交帧解析，
  *          键盘侧本基线不接收旧式下行协议（直接丢弃）。
  * @param   payload: 数据指针
  * @param   len: 数据长度（字节）
  * @retval  None
  */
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

