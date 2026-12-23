/**
  ******************************************************************************
  * @file    bond_store.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧模组的配置与绑定信息持久化实现。
  *          每条记录独占一个 flash 扇区，统一采用“魔数 + 版本 + 载荷 + CRC32”布局，
  *          保存时先擦后写再回读比对，读取时逐项校验并提供安全默认值。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组基础设施层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "bond_store.h"
#include "protocol_v2.h"
#include "common_types.h"

#include <string.h>

/* flash 访问由 HAL 层注入，这里不依赖任何 driver_*。 */
static const hal_flash_ops_t *s_flash = NULL;

/*
 * MODE 记录开机时从 flash 读出来的原始快照，供调试器查看。
 * 它在任何校验之前就被填好，所以即使记录被擦除或损坏也能看到原始字节。
 * 用 refactor/tools/jlink 读
 * （g_bond_dbg_raw / g_bond_dbg_load_ok）。
 */
volatile uint8_t g_bond_dbg_raw[20];
volatile uint8_t g_bond_dbg_load_ok;

/* ------------------------------ 初始化与 flash 访问封装 ------------------------------ */

/**
  * @fn      bond_store_init
  * @brief   记录 HAL 注入的 flash 操作表，后续所有读写都经由它转发。
  * @param   flash_ops: flash 操作表
  * @retval  None
  * @note    本层不直接调用任何驱动，便于在测试环境替换 flash 实现。
  */
void bond_store_init(const hal_flash_ops_t *flash_ops)
{
    s_flash = flash_ops;
}

/**
  * @fn      flash_read_via_hal
  * @brief   通过 HAL 读取 flash，未注入操作表或读接口时判为失败。
  * @param   addr: flash 起始地址
  * @param   len: 读取字节数
  * @param   buf: 目标缓冲区
  * @retval  true 表示读取成功
  */
static bool flash_read_via_hal(uint32_t addr, uint16_t len, uint8_t *buf)
{
    return (s_flash != NULL && s_flash->read != NULL) ? s_flash->read(addr, buf, len) : false;
}

/**
  * @fn      flash_write_via_hal
  * @brief   通过 HAL 写入 flash，未注入操作表或写接口时判为失败。
  * @param   addr: flash 起始地址
  * @param   len: 写入字节数
  * @param   buf: 源数据
  * @retval  true 表示写入成功
  */
static bool flash_write_via_hal(uint32_t addr, uint16_t len, const uint8_t *buf)
{
    return (s_flash != NULL && s_flash->write != NULL) ? s_flash->write(addr, buf, len) : false;
}

/**
  * @fn      flash_erase_via_hal
  * @brief   通过 HAL 擦除 flash，未注入操作表或擦除接口时判为失败。
  * @param   addr: 擦除起始地址
  * @param   len: 擦除字节数
  * @retval  true 表示擦除成功
  */
static bool flash_erase_via_hal(uint32_t addr, uint32_t len)
{
    return (s_flash != NULL && s_flash->erase != NULL) ? s_flash->erase(addr, len) : false;
}

/**
  * @fn      record_crc
  * @brief   计算记录除 CRC 字段以外部分的 CRC32。
  * @param   record: 记录起始地址
  * @param   length_without_crc: 参与计算的字节数
  * @retval  记录的 CRC32 值
  * @note    复用协议层的 CRC32 实现，保证持久化与通信使用同一套校验算法。
  */
static uint32_t record_crc(void *record, size_t length_without_crc)
{
    return protocol_v2_crc32((const uint8_t *)record, length_without_crc);
}

/* --------------------------- 模式配置记录 --------------------------- */

/**
  * @fn      config_defaults
  * @brief   把模式配置填成出厂默认值：BLE 模式、0 通道、回连意图、地址代数全 0。
  * @param   config: 待填充的配置
  * @retval  None
  * @note    记录缺失或校验失败时用它兜底，保证上层总能拿到可用配置。
  */
static void config_defaults(bond_config_t *config)
{
    config->work_mode = DEVICE_MODE_BLE;
    config->ble_channel = 0u;
    config->intent = BOND_INTENT_RECONNECT;
    config->addr_gen[0] = 0u;
    config->addr_gen[1] = 0u;
    config->addr_gen[2] = 0u;
}

/**
  * @fn      bond_store_load_config
  * @brief   从 MODE 扇区读出模式配置，逐项做范围校验并夹到合法区间。
  * @param   out: 读出的配置
  * @retval  true 表示记录有效；false 表示记录缺失、损坏或校验失败
  * @note    无论成败都会填充 out；失败时填入出厂默认值。
  *          读出后立即把原始字节存进 g_bond_dbg_raw 供调试器查看。
  */
bool bond_store_load_config(bond_config_t *out)
{
    bond_config_record_t record;
    uint32_t expected;

    if (out == NULL) {
        return false;
    }
    memset(&record, 0xFF, sizeof(record));
    g_bond_dbg_load_ok = 0u;
    if (!flash_read_via_hal(BOND_STORE_MODE_ADDR, sizeof(record), (uint8_t *)&record)) {
        config_defaults(out);
        return false;
    }
    memcpy((void *)g_bond_dbg_raw, &record, sizeof(g_bond_dbg_raw));
    if (record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION) {
        config_defaults(out);
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        config_defaults(out);
        return false;
    }
    g_bond_dbg_load_ok = 1u;

    out->work_mode = (record.work_mode <= DEVICE_MODE_USB) ? record.work_mode : DEVICE_MODE_BLE;
    out->ble_channel = (record.ble_channel < BOND_STORE_BLE_CHANNEL_MAX)
                           ? record.ble_channel : 0u;
    out->intent = (record.intent <= BOND_INTENT_CLEAR) ? record.intent : BOND_INTENT_RECONNECT;
    out->addr_gen[0] = (record.addr_gen[0] < BOND_STORE_ADDR_GEN_COUNT) ? record.addr_gen[0] : 0u;
    out->addr_gen[1] = (record.addr_gen[1] < BOND_STORE_ADDR_GEN_COUNT) ? record.addr_gen[1] : 0u;
    out->addr_gen[2] = (record.addr_gen[2] < BOND_STORE_ADDR_GEN_COUNT) ? record.addr_gen[2] : 0u;
    return true;
}

/**
  * @fn      bond_store_save_config
  * @brief   把模式配置写入 MODE 扇区：擦除、写入、回读比对。
  * @param   config: 待保存的配置
  * @retval  true 表示写入且回读一致
  * @note    地址代数在落盘前被夹到合法范围，避免上层传入越界值破坏记录。
  */
bool bond_store_save_config(const bond_config_t *config)
{
    bond_config_record_t record;
    bond_config_record_t verify;
    uint8_t i;

    if (config == NULL) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.work_mode = config->work_mode;
    record.ble_channel = config->ble_channel;
    record.intent = config->intent;
    for (i = 0u; i < BOND_STORE_BLE_CHANNEL_MAX; ++i) {
        record.addr_gen[i] = (config->addr_gen[i] < BOND_STORE_ADDR_GEN_COUNT)
                                 ? config->addr_gen[i] : 0u;
    }
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));

    if (!flash_erase_via_hal(BOND_STORE_MODE_ADDR, BOND_STORE_SECTOR_SIZE)) {
        return false;
    }
    if (!flash_write_via_hal(BOND_STORE_MODE_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_MODE_ADDR, sizeof(verify), (uint8_t *)&verify)) {
        return false;
    }
    return (memcmp(&record, &verify, sizeof(record)) == 0);
}

/* --------------------------- Dongle 绑定 ---------------------------- */

/**
  * @fn      bond_store_load_dongle
  * @brief   读出 dongle 绑定记录（对端地址与地址类型）。
  * @param   out: 读出的绑定信息
  * @retval  true 表示存在有效且已绑定的记录；false 表示未绑定或记录损坏
  * @note    失败时 out 被清零，bonded 保持 false，调用方据此走重新配对流程。
  */
bool bond_store_load_dongle(dongle_bond_t *out)
{
    dongle_bond_record_t record;
    uint32_t expected;

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_DONGLE_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    if (record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    if (record.bonded == 0u) {
        return false;
    }
    memcpy(out->peer_addr, record.peer_addr, sizeof(out->peer_addr));
    out->addr_type = record.addr_type;
    out->bonded = true;
    return true;
}

/**
  * @fn      bond_store_save_dongle
  * @brief   持久化 dongle 绑定信息到 DONGLE 扇区，写完回读校验。
  * @param   bond: 待保存的绑定信息
  * @retval  true 表示写入且回读一致
  */
bool bond_store_save_dongle(const dongle_bond_t *bond)
{
    dongle_bond_record_t record;
    dongle_bond_record_t verify;

    if (bond == NULL) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    memcpy(record.peer_addr, bond->peer_addr, sizeof(record.peer_addr));
    record.addr_type = bond->addr_type;
    record.bonded = bond->bonded ? 1u : 0u;
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));

    if (!flash_erase_via_hal(BOND_STORE_DONGLE_ADDR, BOND_STORE_SECTOR_SIZE)) {
        return false;
    }
    if (!flash_write_via_hal(BOND_STORE_DONGLE_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_DONGLE_ADDR, sizeof(verify), (uint8_t *)&verify)) {
        return false;
    }
    return (memcmp(&record, &verify, sizeof(record)) == 0);
}

/**
  * @fn      bond_store_clear_dongle
  * @brief   清除 dongle 绑定：擦除扇区后写回一条 bonded=0 的合法记录。
  * @param   None
  * @retval  None
  * @note    不写回空记录而写“已擦除但校验通过”的记录，便于区分“从未配对”与“已解绑”。
  */
void bond_store_clear_dongle(void)
{
    dongle_bond_record_t record;

    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.bonded = 0u;
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));

    if (flash_erase_via_hal(BOND_STORE_DONGLE_ADDR, BOND_STORE_SECTOR_SIZE)) {
        flash_write_via_hal(BOND_STORE_DONGLE_ADDR, sizeof(record), (uint8_t *)&record);
    }
}

/* ---------------------------- 板级引脚表 ---------------------------- */

/*
 * 调试器可读：上一次保存是真的擦写了，
 * 还是因为已存的表完全一致而跳过。
 */
volatile uint8_t g_bond_dbg_pin_written;
volatile uint8_t g_bond_dbg_pin_count;

/**
  * @fn      bond_store_load_pin_table
  * @brief   从 PIN 扇区读出板级引脚表并按定长条目解包到调用方数组。
  * @param   out: 输出数组
  * @param   capacity: out 可容纳的条目数
  * @param   out_count: 输出实际条目数，可为 NULL
  * @retval  true 表示记录有效且条目数可接受
  * @note    out_count 在函数入口先被清零，失败时调用方拿到的是 0；
  *          g_bond_dbg_pin_count 记录 flash 里声称的条目数，便于诊断损坏记录。
  */
bool bond_store_load_pin_table(pin_entry_t *out, uint8_t capacity, uint8_t *out_count)
{
    pin_table_record_t record;
    uint32_t expected;
    uint8_t count;
    uint8_t i;

    if (out == NULL || capacity == 0u) {
        return false;
    }
    if (out_count != NULL) {
        *out_count = 0u;
    }
    g_bond_dbg_pin_count = 0u;

    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_PIN_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    g_bond_dbg_pin_count = record.count;
    if (record.magic != BOND_STORE_MAGIC || record.version != PIN_MAP_RECORD_VERSION) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    if (record.count == 0u || record.count > PIN_MAP_MAX_ENTRIES ||
        record.count > capacity) {
        return false;
    }
    count = record.count;
    for (i = 0u; i < count; ++i) {
        const uint8_t *raw = &record.entries[i * PIN_MAP_ENTRY_BYTES];

        out[i].pin_id   = raw[0];
        out[i].flags    = raw[1];
        out[i].func     = raw[2];
        out[i].role     = raw[3];
        out[i].role_opt = raw[4];
    }
    if (out_count != NULL) {
        *out_count = count;
    }
    return true;
}

/**
  * @fn      bond_store_save_pin_table
  * @brief   保存板级引脚表；内容与已存记录完全一致时跳过擦写以节省寿命。
  * @param   entries: 引脚表条目数组，count 为 0 时可为 NULL
  * @param   count: 条目数
  * @retval  true 表示保存成功（含跳过擦写的情形）
  * @note    count 为 0 表示清空：擦除扇区后回读确认整片为 0xFF。
  *          主控每次开机都会重推引脚表，因此必须有“内容相同则跳过”的判断。
  */
bool bond_store_save_pin_table(const pin_entry_t *entries, uint8_t count)
{
    pin_table_record_t record;
    pin_table_record_t verify;
    pin_entry_t existing[PIN_MAP_MAX_ENTRIES];
    uint8_t stored_count = 0u;
    uint8_t i;
    bool identical = false;

    if (count > PIN_MAP_MAX_ENTRIES || (count > 0u && entries == NULL)) {
        return false;
    }
    if (count == 0u) {
        uint8_t erased[16];
        uint8_t j;

        if (!flash_erase_via_hal(BOND_STORE_PIN_ADDR, BOND_STORE_SECTOR_SIZE) ||
            !flash_read_via_hal(BOND_STORE_PIN_ADDR, sizeof(erased), erased)) {
            return false;
        }
        for (j = 0u; j < (uint8_t)sizeof(erased); ++j) {
            if (erased[j] != 0xFFu) {
                return false;
            }
        }
        g_bond_dbg_pin_count = 0u;
        g_bond_dbg_pin_written = 1u;
        return true;
    }
        /*
     * 已存的表完全一致时跳过擦+写这一轮。
     * 主控每次开机都会推自己的表，
     * 没有这个判断的话每上一次电就要重写一次这个扇区。
     */
    if (bond_store_load_pin_table(existing, PIN_MAP_MAX_ENTRIES, &stored_count) &&
        stored_count == count) {
        identical = true;
        for (i = 0u; i < count; ++i) {
            if (existing[i].pin_id != entries[i].pin_id ||
                existing[i].flags != entries[i].flags ||
                existing[i].func != entries[i].func ||
                existing[i].role != entries[i].role ||
                existing[i].role_opt != entries[i].role_opt) {
                identical = false;
                break;
            }
        }
    }
    if (identical) {
        g_bond_dbg_pin_written = 0u;
        return true;
    }

    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = PIN_MAP_RECORD_VERSION;
    record.count = count;
    for (i = 0u; i < count; ++i) {
        uint8_t *raw = &record.entries[i * PIN_MAP_ENTRY_BYTES];

        raw[0] = entries[i].pin_id;
        raw[1] = entries[i].flags;
        raw[2] = entries[i].func;
        raw[3] = entries[i].role;
        raw[4] = entries[i].role_opt;
    }
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));

    if (!flash_erase_via_hal(BOND_STORE_PIN_ADDR, BOND_STORE_SECTOR_SIZE)) {
        return false;
    }
    if (!flash_write_via_hal(BOND_STORE_PIN_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_PIN_ADDR, sizeof(verify), (uint8_t *)&verify)) {
        return false;
    }
    g_bond_dbg_pin_written = 1u;
    return (memcmp(&record, &verify, sizeof(record)) == 0);
}

/* ---------------------------- 电池采样配置记录 ---------------------- */

/**
  * @fn      bond_store_load_battery_config
  * @brief   读出电池采样配置：采样周期、分压比与电量来源。
  * @param   period_ms: 输出采样周期，单位毫秒
  * @param   divider_ratio: 输出分压比
  * @param   source: 输出电量来源选择
  * @retval  true 表示记录有效；false 表示无记录或字段越界
  * @note    所有范围检查并在同一条判断里完成，任一字段越界即整条记录作废，
  *          由调用方改用默认值。
  */
bool bond_store_load_battery_config(uint16_t *period_ms, uint16_t *divider_ratio,
                                    uint8_t *source)
{
    battery_config_record_t record;
    uint32_t expected;

    if (period_ms == NULL || divider_ratio == NULL || source == NULL) {
        return false;
    }
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_BATTERY_ADDR, sizeof(record), (uint8_t *)&record) ||
        record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION ||
        record.source > 1u || record.sample_period_ms < 20u ||
        record.sample_period_ms > 60000u || record.divider_ratio < 10u ||
        record.divider_ratio > 640u) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    *period_ms = record.sample_period_ms;
    *divider_ratio = record.divider_ratio;
    *source = record.source;
    return true;
}

/**
  * @fn      bond_store_save_battery_config
  * @brief   保存电池采样配置到 BATTERY 扇区，写完回读校验。
  * @param   period_ms: 采样周期，单位毫秒
  * @param   divider_ratio: 分压比
  * @param   source: 电量来源选择
  * @retval  true 表示写入且回读一致
  * @note    入参先做范围校验，越界直接拒绝，避免把非法值写进 flash。
  */
bool bond_store_save_battery_config(uint16_t period_ms, uint16_t divider_ratio,
                                    uint8_t source)
{
    battery_config_record_t record;
    battery_config_record_t verify;

    if (period_ms < 20u || period_ms > 60000u ||
        divider_ratio < 10u || divider_ratio > 640u || source > 1u) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.source = source;
    record.sample_period_ms = period_ms;
    record.divider_ratio = divider_ratio;
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_BATTERY_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_BATTERY_ADDR, sizeof(record),
                             (const uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_BATTERY_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
}

/* ---------------------------- HID CCC 订阅记录 ---------------------- */

/**
  * @fn      bond_store_load_hid_ccc
  * @brief   读出已绑定主机的 HID CCC 订阅状态。
  * @param   ccc: 输出缓冲区，长度 BOND_STORE_HID_CCC_LEN 字节
  * @retval  true 表示记录有效
  * @note    ccc 在入口先被清零，失败时调用方拿到全 0 即“均未订阅”。
  */
bool bond_store_load_hid_ccc(uint8_t ccc[BOND_STORE_HID_CCC_LEN])
{
    hid_ccc_record_t record;
    uint32_t expected;

    if (ccc == NULL) {
        return false;
    }
    memset(ccc, 0, BOND_STORE_HID_CCC_LEN);
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_HID_CCC_ADDR, sizeof(record),
                            (uint8_t *)&record) ||
        record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION ||
        record.length != BOND_STORE_HID_CCC_LEN) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    memcpy(ccc, record.ccc, BOND_STORE_HID_CCC_LEN);
    return true;
}

/**
  * @fn      bond_store_save_hid_ccc
  * @brief   保存 HID CCC 订阅状态到 HID_CCC 扇区，写完回读校验。
  * @param   ccc: 待保存的订阅状态
  * @retval  true 表示写入且回读一致
  */
bool bond_store_save_hid_ccc(const uint8_t ccc[BOND_STORE_HID_CCC_LEN])
{
    hid_ccc_record_t record;
    hid_ccc_record_t verify;

    if (ccc == NULL) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.length = BOND_STORE_HID_CCC_LEN;
    memcpy(record.ccc, ccc, BOND_STORE_HID_CCC_LEN);
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_HID_CCC_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_HID_CCC_ADDR, sizeof(record),
                             (const uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_HID_CCC_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
}

/* ---------------------------- BLE 绑定主机地址 ---------------------- */

/**
  * @fn      ble_peer_record_read
  * @brief   读取 BLE 对端地址记录整块，并完成魔数、版本、条目数与 CRC 校验。
  * @param   record: 输出的记录缓冲
  * @retval  true 表示记录完整有效
  * @note    内容先按 0xFF 预填，读取失败时调用方看到的是擦除态而非脏数据。
  */
static bool ble_peer_record_read(ble_peer_record_t *record)
{
    uint32_t expected;

    memset(record, 0xFF, sizeof(*record));
    if (!flash_read_via_hal(BOND_STORE_BLE_PEER_ADDR, sizeof(*record),
                            (uint8_t *)record)) {
        return false;
    }
    if (record->magic != BOND_STORE_MAGIC ||
        record->version != BOND_STORE_VERSION ||
        record->count > BOND_STORE_BLE_PEER_MAX) {
        return false;
    }
    expected = record_crc(record, sizeof(*record) - sizeof(record->crc32));
    return expected == record->crc32;
}

/**
  * @fn      bond_store_load_ble_peer
  * @brief   按本地地址查表，取出该通道对应已绑定主机的地址与地址类型。
  * @param   local_addr: 本端在该通道使用的 6 字节地址
  * @param   peer_addr: 输出的对端 6 字节地址
  * @param   addr_type: 输出的对端地址类型
  * @retval  true 表示找到对应绑定
  * @note    地址表按本地地址定向查找，供回连时发起定向广播。
  */
bool bond_store_load_ble_peer(const uint8_t local_addr[6], uint8_t peer_addr[6],
                              uint8_t *addr_type)
{
    ble_peer_record_t record;
    uint8_t i;

    if (local_addr == NULL || peer_addr == NULL || addr_type == NULL ||
        !ble_peer_record_read(&record)) {
        return false;
    }
    for (i = 0u; i < record.count; ++i) {
        if (record.entries[i].used &&
            memcmp(record.entries[i].local_addr, local_addr, 6u) == 0) {
            memcpy(peer_addr, record.entries[i].peer_addr, 6u);
            *addr_type = record.entries[i].addr_type;
            return true;
        }
    }
    return false;
}

/**
  * @fn      bond_store_save_ble_peer
  * @brief   写入或更新一条“本地地址 → 对端地址”绑定，必要时整块重写地址表。
  * @param   local_addr: 本端 6 字节地址
  * @param   peer_addr: 对端 6 字节地址
  * @param   addr_type: 对端地址类型
  * @retval  true 表示已落盘（含内容未变的直接返回）或回读一致
  * @note    记录不存在时新建条目；条目已满时覆盖第 0 项。
  *          内容完全一致时直接返回成功，避免无谓的擦写磨损。
  */
bool bond_store_save_ble_peer(const uint8_t local_addr[6],
                              const uint8_t peer_addr[6], uint8_t addr_type)
{
    ble_peer_record_t record;
    ble_peer_record_t verify;
    uint8_t i;
    bool found = false;

    if (local_addr == NULL || peer_addr == NULL) {
        return false;
    }
    if (!ble_peer_record_read(&record)) {
        memset(&record, 0, sizeof(record));
        record.magic = BOND_STORE_MAGIC;
        record.version = BOND_STORE_VERSION;
    }
    for (i = 0u; i < record.count; ++i) {
        if (record.entries[i].used &&
            memcmp(record.entries[i].local_addr, local_addr, 6u) == 0) {
            if (record.entries[i].addr_type == addr_type &&
                memcmp(record.entries[i].peer_addr, peer_addr, 6u) == 0) {
                return true;
            }
            memcpy(record.entries[i].peer_addr, peer_addr, 6u);
            record.entries[i].addr_type = addr_type;
            found = true;
            break;
        }
    }
    if (!found) {
        if (record.count < BOND_STORE_BLE_PEER_MAX) {
            i = record.count++;
        } else {
            i = 0u;
        }
        memset(&record.entries[i], 0, sizeof(record.entries[i]));
        memcpy(record.entries[i].local_addr, local_addr, 6u);
        memcpy(record.entries[i].peer_addr, peer_addr, 6u);
        record.entries[i].addr_type = addr_type;
        record.entries[i].used = 1u;
    }
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_BLE_PEER_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_BLE_PEER_ADDR, sizeof(record),
                             (const uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_BLE_PEER_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
}

/**
  * @fn      bond_store_clear_ble_peers
  * @brief   擦除 BLE 对端地址表扇区，一次性清掉所有通道的绑定。
  * @param   None
  * @retval  None
  * @note    刻意忽略擦除结果：调用方通常处在清配对流程中，
  *          即使失败也保持“无记录”语义，下次写入时会重新擦写。
  */
void bond_store_clear_ble_peers(void)
{
    (void)flash_erase_via_hal(BOND_STORE_BLE_PEER_ADDR, BOND_STORE_SECTOR_SIZE);
}

/* ---------------------------- BLE HID VID/PID 记录 ------------------ */

/**
  * @fn      bond_store_load_ble_ids
  * @brief   读出模组 BLE HID 的 VID/PID（DIS PnP ID）。
  * @param   vid: 输出厂商号
  * @param   pid: 输出产品号
  * @retval  true 表示记录有效
  * @note    两者任一为 0 都视为无效记录，避免把空值当成合法标识。
  */
bool bond_store_load_ble_ids(uint16_t *vid, uint16_t *pid)
{
    ble_ids_record_t record;
    uint32_t expected;

    if (vid == NULL || pid == NULL) {
        return false;
    }
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_BLE_IDS_ADDR, sizeof(record),
                            (uint8_t *)&record) ||
        record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION ||
        record.vid == 0u || record.pid == 0u) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    *vid = record.vid;
    *pid = record.pid;
    return true;
}

/**
  * @fn      bond_store_save_ble_ids
  * @brief   保存 BLE HID 的 VID/PID 到 BLE_IDS 扇区，写完回读校验。
  * @param   vid: 厂商号，为 0 时拒绝保存
  * @param   pid: 产品号，为 0 时拒绝保存
  * @retval  true 表示写入且回读一致
  */
bool bond_store_save_ble_ids(uint16_t vid, uint16_t pid)
{
    ble_ids_record_t record;
    ble_ids_record_t verify;

    if (vid == 0u || pid == 0u) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.vid = vid;
    record.pid = pid;
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_BLE_IDS_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_BLE_IDS_ADDR, sizeof(record),
                             (const uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_BLE_IDS_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
}

/* ---------------------------- BLE DIS 身份记录 ---------------------- */

/**
  * @fn      bond_store_load_ble_identity
  * @brief   读出 BLE DIS 的制造商名称与产品名称，并补字符串结尾符。
  * @param   manufacturer: 制造商名称输出缓冲
  * @param   manufacturer_len: 输出制造商名称长度
  * @param   product: 产品名称输出缓冲
  * @param   product_len: 输出产品名称长度
  * @retval  true 表示记录有效
  * @note    调用方缓冲必须比 BOND_STORE_BLE_*_MAX 多留 1 字节用于 '\0'；
  *          长度为 0 或超上限的记录一律视为无效。
  */
bool bond_store_load_ble_identity(char *manufacturer, uint8_t *manufacturer_len,
                                  char *product, uint8_t *product_len)
{
    ble_identity_record_t record;
    uint32_t expected;

    if (manufacturer == NULL || manufacturer_len == NULL ||
        product == NULL || product_len == NULL) {
        return false;
    }
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_BLE_IDENTITY_ADDR, sizeof(record),
                            (uint8_t *)&record) ||
        record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION ||
        record.manufacturer_len == 0u ||
        record.manufacturer_len > BOND_STORE_BLE_MANUFACTURER_MAX ||
        record.product_len == 0u ||
        record.product_len > BOND_STORE_BLE_PRODUCT_MAX) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    memcpy(manufacturer, record.manufacturer, record.manufacturer_len);
    manufacturer[record.manufacturer_len] = '\0';
    memcpy(product, record.product, record.product_len);
    product[record.product_len] = '\0';
    *manufacturer_len = record.manufacturer_len;
    *product_len = record.product_len;
    return true;
}

/**
  * @fn      bond_store_save_ble_identity
  * @brief   保存 BLE DIS 的制造商名称与产品名称，写完回读校验。
  * @param   manufacturer: 制造商名称
  * @param   manufacturer_len: 制造商名称长度
  * @param   product: 产品名称
  * @param   product_len: 产品名称长度
  * @retval  true 表示写入且回读一致
  * @note    长度必须在 1 与对应上限之间，否则拒绝写入。
  */
bool bond_store_save_ble_identity(const char *manufacturer, uint8_t manufacturer_len,
                                  const char *product, uint8_t product_len)
{
    ble_identity_record_t record;
    ble_identity_record_t verify;

    if (manufacturer == NULL || product == NULL ||
        manufacturer_len == 0u ||
        manufacturer_len > BOND_STORE_BLE_MANUFACTURER_MAX ||
        product_len == 0u || product_len > BOND_STORE_BLE_PRODUCT_MAX) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.manufacturer_len = manufacturer_len;
    memcpy(record.manufacturer, manufacturer, manufacturer_len);
    record.product_len = product_len;
    memcpy(record.product, product, product_len);
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_BLE_IDENTITY_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_BLE_IDENTITY_ADDR, sizeof(record),
                             (const uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_BLE_IDENTITY_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
}

/* ---------------------------- USB 标识缓存与自动同步开关 ------------ */

/**
  * @fn      bond_store_load_usb_config
  * @brief   读出模组缓存的 USB 标识（VID/PID、产品名、厂商名）与自动同步开关。
  * @param   vid: 输出厂商号
  * @param   pid: 输出产品号
  * @param   name: 产品名输出缓冲
  * @param   name_len: 输出产品名长度
  * @param   manufacturer: 厂商名输出缓冲
  * @param   manufacturer_len: 输出厂商名长度
  * @param   auto_sync: 输出自动同步开关状态
  * @retval  true 表示记录有效
  * @note    未定义 BOND_STORE_USB_CONFIG_ADDR 的平台没有该扇区，
  *          此时直接返回 false，由调用方使用默认标识。
  */
bool bond_store_load_usb_config(uint16_t *vid, uint16_t *pid,
                                char *name, uint8_t *name_len,
                                char *manufacturer, uint8_t *manufacturer_len,
                                bool *auto_sync)
{
#ifdef BOND_STORE_USB_CONFIG_ADDR
    usb_config_record_t record;
    uint32_t expected;
#endif

    if (vid == NULL || pid == NULL || name == NULL || name_len == NULL ||
        manufacturer == NULL || manufacturer_len == NULL || auto_sync == NULL) {
        return false;
    }
#ifdef BOND_STORE_USB_CONFIG_ADDR
    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_USB_CONFIG_ADDR, sizeof(record),
                            (uint8_t *)&record) ||
        record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION ||
        record.auto_sync > 1u || record.vid == 0u || record.pid == 0u ||
        record.name_len == 0u || record.name_len > BOND_STORE_USB_NAME_MAX ||
        record.manufacturer_len == 0u ||
        record.manufacturer_len > BOND_STORE_USB_MANUFACTURER_MAX) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    *vid = record.vid;
    *pid = record.pid;
    memcpy(name, record.name, record.name_len);
    name[record.name_len] = '\0';
    *name_len = record.name_len;
    memcpy(manufacturer, record.manufacturer, record.manufacturer_len);
    manufacturer[record.manufacturer_len] = '\0';
    *manufacturer_len = record.manufacturer_len;
    *auto_sync = (record.auto_sync != 0u);
    return true;
#else
    (void)vid; (void)pid; (void)name; (void)name_len;
    (void)manufacturer; (void)manufacturer_len; (void)auto_sync;
    return false;
#endif
}

/**
  * @fn      bond_store_save_usb_config
  * @brief   保存模组缓存的主控 USB 标识与自动同步开关，写完回读校验。
  * @param   vid: 厂商号，为 0 时拒绝保存
  * @param   pid: 产品号，为 0 时拒绝保存
  * @param   name: 产品名
  * @param   name_len: 产品名长度
  * @param   manufacturer: 厂商名
  * @param   manufacturer_len: 厂商名长度
  * @param   auto_sync: 自动同步开关
  * @retval  true 表示写入且回读一致
  * @note    名称与厂商名必须为可打印 ASCII 且不能全是空格，
  *          否则主机会显示空字符串，等同于把设备“隐身”。
  *          未定义 BOND_STORE_USB_CONFIG_ADDR 的平台直接返回 false。
  */
bool bond_store_save_usb_config(uint16_t vid, uint16_t pid,
                                const char *name, uint8_t name_len,
                                const char *manufacturer, uint8_t manufacturer_len,
                                bool auto_sync)
{
#ifdef BOND_STORE_USB_CONFIG_ADDR
    usb_config_record_t record;
    usb_config_record_t verify;
    uint8_t i;
    bool visible_name = false;
    bool visible_manufacturer = false;

    if (vid == 0u || pid == 0u || name == NULL || manufacturer == NULL ||
        name_len == 0u || name_len > BOND_STORE_USB_NAME_MAX ||
        manufacturer_len == 0u ||
        manufacturer_len > BOND_STORE_USB_MANUFACTURER_MAX) {
        return false;
    }
    for (i = 0u; i < name_len; ++i) {
        if (name[i] < 0x20 || name[i] > 0x7E) {
            return false;
        }
        if (name[i] != ' ') {
            visible_name = true;
        }
    }
    for (i = 0u; i < manufacturer_len; ++i) {
        if (manufacturer[i] < 0x20 || manufacturer[i] > 0x7E) {
            return false;
        }
        if (manufacturer[i] != ' ') {
            visible_manufacturer = true;
        }
    }
    if (!visible_name || !visible_manufacturer) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.auto_sync = auto_sync ? 1u : 0u;
    record.vid = vid;
    record.pid = pid;
    record.name_len = name_len;
    memcpy(record.name, name, name_len);
    record.manufacturer_len = manufacturer_len;
    memcpy(record.manufacturer, manufacturer, manufacturer_len);
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (!flash_erase_via_hal(BOND_STORE_USB_CONFIG_ADDR, BOND_STORE_SECTOR_SIZE) ||
        !flash_write_via_hal(BOND_STORE_USB_CONFIG_ADDR, sizeof(record),
                             (uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_USB_CONFIG_ADDR, sizeof(verify),
                            (uint8_t *)&verify)) {
        return false;
    }
    return memcmp(&record, &verify, sizeof(record)) == 0;
#else
    (void)vid; (void)pid; (void)name; (void)name_len;
    (void)manufacturer; (void)manufacturer_len; (void)auto_sync;
    return false;
#endif
}

/* ---------------------------- 工厂复位 ------------------------------ */

/**
  * @fn      bond_store_factory_reset
  * @brief   逐个擦除全部持久化扇区，并回读前 16 字节确认已回到 0xFF 擦除态。
  * @param   None
  * @retval  true 表示所有扇区均已擦除并校验通过
  * @note    任一扇区擦除失败即中止，不继续擦后面的扇区；
  *          校验时只抽查每片扇区开头 16 字节，属于成本与可信度的折中。
  */
bool bond_store_factory_reset(void)
{
    static const uint32_t sectors[] = {
        BOND_STORE_MODE_ADDR,
        BOND_STORE_NAME_ADDR,
        BOND_STORE_PIN_ADDR,
        BOND_STORE_BATTERY_ADDR,
        BOND_STORE_DONGLE_ADDR,
        BOND_STORE_LOCAL_BOND_ADDR,
        BOND_STORE_HID_CCC_ADDR,
        BOND_STORE_BLE_PEER_ADDR,
        BOND_STORE_BLE_IDS_ADDR,
        BOND_STORE_BLE_IDENTITY_ADDR,
#ifdef BOND_STORE_USB_CONFIG_ADDR
        BOND_STORE_USB_CONFIG_ADDR,
#endif
        BOND_STORE_BLE_BOND_ADDR,
        BOND_STORE_BLE_SERVICE_ADDR,
        BOND_STORE_BLE_KEY_ADDR,
    };
    uint8_t verify[16];
    uint8_t i;
    uint8_t j;

    for (i = 0u; i < (uint8_t)(sizeof(sectors) / sizeof(sectors[0])); ++i) {
        if (!flash_erase_via_hal(sectors[i], BOND_STORE_SECTOR_SIZE)) {
            return false;
        }
        if (!flash_read_via_hal(sectors[i], sizeof(verify), verify)) {
            return false;
        }
        for (j = 0u; j < (uint8_t)sizeof(verify); ++j) {
            if (verify[j] != 0xFFu) {
                return false;
            }
        }
    }
    return true;
}

/* ---------------------------- 蓝牙名称记录 -------------------------- */

/*
 * 调试器可读，与 g_bond_dbg_raw 同理：
 * 显示 NAME 记录开机时里面到底是什么，
 * 即使它已经被擦除或损坏。
 */
volatile uint8_t g_bond_dbg_name_len;
volatile uint8_t g_bond_dbg_name_ok;

/**
  * @fn      bond_store_load_name
  * @brief   读出 BLE 广播名称并做 CRC 与长度校验。
  * @param   out: 名称输出缓冲
  * @param   capacity: out 可用字节数
  * @param   out_length: 输出实际名称长度，可为 NULL
  * @retval  true 表示读到非空名称；false 表示无名称、记录损坏或参数非法
  * @note    名称长度超过 capacity 时截断到 capacity-1，并保证以 '\0' 结尾。
  */
bool bond_store_load_name(char *out, uint8_t capacity, uint8_t *out_length)
{
    ble_name_record_t record;
    uint32_t expected;
    uint8_t length;

    if (out == NULL || capacity == 0u) {
        return false;
    }
    out[0] = '\0';
    if (out_length != NULL) {
        *out_length = 0u;
    }
    g_bond_dbg_name_ok = 0u;
    g_bond_dbg_name_len = 0u;

    memset(&record, 0xFF, sizeof(record));
    if (!flash_read_via_hal(BOND_STORE_NAME_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    g_bond_dbg_name_len = record.length;
    if (record.magic != BOND_STORE_MAGIC || record.version != BOND_STORE_VERSION) {
        return false;
    }
    expected = record_crc(&record, sizeof(record) - sizeof(record.crc32));
    if (expected != record.crc32) {
        return false;
    }
    /*
     * 过了 CRC 但长度越界的记录只可能来自手工改过的镜像，
     * 当作不存在处理。
     */
    if (record.length > BOND_STORE_BLE_NAME_MAX) {
        return false;
    }
    length = record.length;
    if (length >= capacity) {
        length = (uint8_t)(capacity - 1u);
    }
    memcpy(out, record.text, length);
    out[length] = '\0';
    if (out_length != NULL) {
        *out_length = length;
    }
    g_bond_dbg_name_ok = 1u;
    return (length > 0u);
}

/**
  * @fn      bond_store_save_name
  * @brief   保存 BLE 广播名称到 NAME 扇区，写完回读校验。
  * @param   name: 名称字符串，length 为 0 时可为 NULL
  * @param   length: 名称长度，不得超过 BOND_STORE_BLE_NAME_MAX
  * @retval  true 表示写入且回读一致
  * @note    length 为 0 表示保存空名称，用于清除自定义名称。
  */
bool bond_store_save_name(const char *name, uint8_t length)
{
    ble_name_record_t record;
    ble_name_record_t verify;

    if (length > BOND_STORE_BLE_NAME_MAX) {
        return false;
    }
    if (length > 0u && name == NULL) {
        return false;
    }
    memset(&record, 0, sizeof(record));
    record.magic = BOND_STORE_MAGIC;
    record.version = BOND_STORE_VERSION;
    record.length = length;
    if (length > 0u) {
        memcpy(record.text, name, length);
    }
    record.crc32 = record_crc(&record, sizeof(record) - sizeof(record.crc32));

    if (!flash_erase_via_hal(BOND_STORE_NAME_ADDR, BOND_STORE_SECTOR_SIZE)) {
        return false;
    }
    if (!flash_write_via_hal(BOND_STORE_NAME_ADDR, sizeof(record), (uint8_t *)&record)) {
        return false;
    }
    memset(&verify, 0, sizeof(verify));
    if (!flash_read_via_hal(BOND_STORE_NAME_ADDR, sizeof(verify), (uint8_t *)&verify)) {
        return false;
    }
    return (memcmp(&record, &verify, sizeof(record)) == 0);
}
