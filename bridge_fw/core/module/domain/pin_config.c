#include "pin_config.h"

#include <string.h>

#include "bond_store.h"
#include "protocol_v2.h"
#include "v2_debug.h"

/*
 * 板级配置的持有者。把线上条目翻成硬件调用、
 * 校验主控发来的一切、并回答固件其余部分对「角色」的查询。
 * 这里没有任何 SDK／driver 调用：硬件访问统一走注入的 hal_gpio_ops_t，
 * 和其它所有领域模块完全一样。
 */

volatile uint8_t g_pin_dbg_entries;
volatile uint8_t g_pin_dbg_apply_ok;
volatile uint8_t g_pin_dbg_apply_fail;
volatile uint8_t g_pin_dbg_rejected_index;
volatile uint8_t g_pin_dbg_commit_ok;
volatile uint8_t g_pin_dbg_commit_fail;
volatile uint8_t g_pin_dbg_loaded_from_flash;
volatile uint32_t g_pin_dbg_levels;
volatile uint32_t g_pin_dbg_valid;

/* 默认不占用额外GPIO，电量与充电状态由主控下发。 */
static const pin_entry_t s_default_table[1] = { { 0 } };

#define DEFAULT_TABLE_COUNT 0u

static const hal_gpio_ops_t *s_gpio;
static pin_entry_t s_table[PIN_MAP_MAX_ENTRIES];
static uint8_t s_count;
static uint8_t s_last_error = PIN_MAP_ID_NONE;
/*
 * 当前作用在硬件上的那张表的指纹，
 * 随每一帧 STATUS 一起上报，主控据此判断自己的配置有没有落地。
 */
static uint8_t s_profile_tag;

static uint8_t table_tag(const pin_entry_t *table, uint8_t count);

/* ------------------------------- 内部辅助 ------------------------------ */

static uint8_t resolve_owner(const pin_entry_t *entry)
{
    uint8_t owner = (uint8_t)(entry->flags & PIN_FLAG_OWNER_MASK);

    if (owner == PIN_FLAG_OWNER_AUTO) {
        owner = PIN_FLAG_OWNER_CPU;
    }
    return owner;
}

static void fill_setup(const pin_entry_t *entry, pin_setup_t *setup)
{
    setup->pin_id    = entry->pin_id;
    setup->owner     = resolve_owner(entry);
    setup->is_output = (uint8_t)((entry->flags & PIN_FLAG_DIR_OUTPUT) ? 1u : 0u);
    setup->pull      = (uint8_t)((entry->flags & PIN_FLAG_PULL_MASK) >> PIN_FLAG_PULL_SHIFT);
    setup->func      = entry->func;
    setup->level     = (uint8_t)((entry->flags & PIN_FLAG_LEVEL_HIGH) ? 1u : 0u);
}

static bool is_valid_role(uint8_t role)
{
    /* 电池和充电状态仅来自主控，不允许引脚承担外设角色。 */
    return role == (uint8_t)PIN_ROLE_NONE;
}

/*
 * 对候选表做全量校验。
 * 每一项检查都会把出错下标留在 s_last_error 里，
 * 主控的控制台因此能指出该改哪一条。
 */
static bool validate_table(const pin_entry_t *table, uint8_t count)
{
    uint8_t i;
    uint8_t j;

    if (count == 0u || count > PIN_MAP_MAX_ENTRIES) {
        s_last_error = PIN_MAP_ID_NONE;
        return false;
    }
    for (i = 0u; i < count; ++i) {
        const pin_entry_t *entry = &table[i];

        s_last_error = i;
        if (entry->pin_id > PIN_MAP_ID_MAX) {
            return false;
        }
        if (PIN_MAP_IS_LOCKED(entry->pin_id)) {
            RF_V2_DBG_W("[RF][PIN] entry %d: pin %d is locked (SWD/UART)\r\n",
                        (int)i, (int)entry->pin_id);
            return false;
        }
        if (PIN_MAP_IS_RESERVED(entry->pin_id)) {
            RF_V2_DBG_W("[RF][PIN] entry %d: pin %d is reserved (charge detect)\r\n",
                        (int)i, (int)entry->pin_id);
            return false;
        }
        if (!is_valid_role(entry->role)) {
            RF_V2_DBG_W("[RF][PIN] entry %d: role %d not supported\r\n",
                        (int)i, (int)entry->role);
            return false;
        }
        if (((entry->flags & PIN_FLAG_OWNER_MASK) == PIN_FLAG_OWNER_PMU) &&
            (entry->flags & PIN_FLAG_DIR_OUTPUT)) {
                        /*
             * 这条路径上 PMU 的 GPIO 只作输入用；
             * 驱动它们不在 P1 范围内，而且会静默地什么都不做。
             */
            RF_V2_DBG_W("[RF][PIN] entry %d: PMU output not supported\r\n", (int)i);
            return false;
        }
        if (entry->func != PIN_MAP_FUNC_GPIO || entry->role_opt != 0u) {
            return false;
        }
        for (j = 0u; j < i; ++j) {
            if (table[j].pin_id == entry->pin_id) {
                RF_V2_DBG_W("[RF][PIN] entry %d: duplicate pin %d\r\n",
                            (int)i, (int)entry->pin_id);
                return false;
            }
            if (entry->role != (uint8_t)PIN_ROLE_NONE && table[j].role == entry->role) {
                RF_V2_DBG_W("[RF][PIN] entry %d: role %d declared twice\r\n",
                            (int)i, (int)entry->role);
                return false;
            }
        }
    }
    s_last_error = PIN_MAP_ID_NONE;
    return true;
}

static bool apply_table(const pin_entry_t *table, uint8_t count)
{
    uint8_t i;

    if (s_gpio == NULL || s_gpio->apply == NULL) {
        return false;
    }
    for (i = 0u; i < count; ++i) {
        pin_setup_t setup;

        fill_setup(&table[i], &setup);
        if (!s_gpio->apply(&setup)) {
            g_pin_dbg_apply_fail++;
            RF_V2_DBG_W("[RF][PIN] entry %d: hardware refused pin %d\r\n",
                        (int)i, (int)setup.pin_id);
            return false;
        }
    }
    g_pin_dbg_apply_ok++;
    g_pin_dbg_entries = count;
        /*
     * 把此刻真正落在硬件上的那张表的线上格式指纹缓存下来。
     * 在改表的时候算，而不是用的时候算：
     * STATUS 每 200ms 就要一次，而这里是表唯一可能变的地方。
     */
    s_profile_tag = table_tag(table, count);
    return true;
}

/*
 * 按线上布局对表算 CRC-8，
 * 这样主控可以直接和自己想要的表的指纹比对，
 * 两边都不必维护一张哈希表。
 */
static uint8_t table_tag(const pin_entry_t *table, uint8_t count)
{
    uint8_t raw[PIN_MAP_MAX_ENTRIES * PROTOCOL_V2_PIN_ENTRY_BYTES];
    uint8_t i;

    if (count > PIN_MAP_MAX_ENTRIES) {
        count = PIN_MAP_MAX_ENTRIES;
    }
    for (i = 0u; i < count; ++i) {
        raw[i * PROTOCOL_V2_PIN_ENTRY_BYTES + 0u] = table[i].pin_id;
        raw[i * PROTOCOL_V2_PIN_ENTRY_BYTES + 1u] = table[i].flags;
        raw[i * PROTOCOL_V2_PIN_ENTRY_BYTES + 2u] = table[i].func;
        raw[i * PROTOCOL_V2_PIN_ENTRY_BYTES + 3u] = table[i].role;
        raw[i * PROTOCOL_V2_PIN_ENTRY_BYTES + 4u] = table[i].role_opt;
    }
    return protocol_v2_profile_tag(raw, count);
}

/* ------------------------------- 对外接口 ------------------------------ */

void pin_config_init(const hal_gpio_ops_t *gpio)
{
    uint8_t count = 0u;

    s_gpio = gpio;
    s_last_error = PIN_MAP_ID_NONE;

    if (bond_store_load_pin_table(s_table, PIN_MAP_MAX_ENTRIES, &count) &&
        validate_table(s_table, count)) {
        g_pin_dbg_loaded_from_flash = 1u;
        RF_V2_DBG_I("[RF][PIN] profile loaded from flash, %d entries\r\n", (int)count);
    } else {
        memcpy(s_table, s_default_table, sizeof(s_default_table));
        count = DEFAULT_TABLE_COUNT;
        g_pin_dbg_loaded_from_flash = 0u;
        RF_V2_DBG_I("[RF][PIN] no stored profile, %d default entries\r\n", (int)count);
    }
    s_count = count;
    (void)apply_table(s_table, s_count);
}

bool pin_config_set_table(const uint8_t *entries, uint8_t count)
{
    pin_entry_t candidate[PIN_MAP_MAX_ENTRIES];
    uint8_t i;

    if (entries == NULL || count == 0u || count > PIN_MAP_MAX_ENTRIES) {
        return false;
    }
    for (i = 0u; i < count; ++i) {
        const uint8_t *raw = &entries[i * PIN_MAP_ENTRY_BYTES];
        candidate[i].pin_id   = raw[0];
        candidate[i].flags    = raw[1];
        candidate[i].func     = raw[2];
        candidate[i].role     = raw[3];
        candidate[i].role_opt = raw[4];
    }
    if (!validate_table(candidate, count)) {
        g_pin_dbg_rejected_index = s_last_error;
        return false;
    }
    /* 先校验再应用：一张只应用了一半的表比一张坏表更糟。 */
    if (!apply_table(candidate, count)) {
                /*
         * 被拒的那张表的前几条可能已经落到硬件上了，
         * 而 RAM 里的副本还描述着旧表。
         * 把旧表重新写回去，让硬件和 RAM 重新一致；
         * 否则电源路径会去读一只没人声明过的引脚。
         */
        RF_V2_DBG_W("[RF][PIN] apply failed, restoring previous %d entries\r\n",
                    (int)s_count);
        (void)apply_table(s_table, s_count);
        return false;
    }
    memcpy(s_table, candidate, (size_t)count * sizeof(s_table[0]));
    s_count = count;
    g_pin_dbg_rejected_index = PIN_MAP_ID_NONE;
    RF_V2_DBG_I("[RF][PIN] table applied (%d entries, not committed)\r\n", (int)count);
    return true;
}

bool pin_config_commit(void)
{
    if (s_count == 0u) {
        /* 默认表没有额外 GPIO 条目：若 Flash 仍留有旧表则擦除，否则幂等成功，
         * 让主控在 RESET_PIN_CONFIG 之后再次 COMMIT 不会收到失败。 */
        pin_entry_t existing[PIN_MAP_MAX_ENTRIES];
        uint8_t stored_count = 0u;

        if (!bond_store_load_pin_table(existing, PIN_MAP_MAX_ENTRIES, &stored_count)) {
            return true;
        }
        if (!bond_store_save_pin_table(s_table, 0u)) {
            g_pin_dbg_commit_fail++;
            return false;
        }
        g_pin_dbg_commit_ok++;
        return true;
    }
    if (!bond_store_save_pin_table(s_table, s_count)) {
        g_pin_dbg_commit_fail++;
        RF_V2_DBG_W("[RF][PIN] commit failed\r\n");
        return false;
    }
    g_pin_dbg_commit_ok++;
    RF_V2_DBG_I("[RF][PIN] table committed (%d entries)\r\n", (int)s_count);
    return true;
}

bool pin_config_reset_defaults(void)
{
    memcpy(s_table, s_default_table, sizeof(s_default_table));
    s_count = DEFAULT_TABLE_COUNT;
    if (!apply_table(s_table, s_count)) {
        return false;
    }
    if (!bond_store_save_pin_table(s_table, s_count)) {
        return false;
    }
    RF_V2_DBG_I("[RF][PIN] restored default profile\r\n");
    return true;
}

uint8_t pin_config_count(void)
{
    return s_count;
}

uint8_t pin_config_profile_tag(void)
{
    return s_profile_tag;
}

const pin_entry_t *pin_config_entry(uint8_t index)
{
    return (index < s_count) ? &s_table[index] : NULL;
}

uint8_t pin_config_role_pin(pin_role_t role)
{
    uint8_t i;

    if (role == PIN_ROLE_NONE) {
        return PIN_MAP_ID_NONE;
    }
    for (i = 0u; i < s_count; ++i) {
        if (s_table[i].role == (uint8_t)role) {
            return s_table[i].pin_id;
        }
    }
    return PIN_MAP_ID_NONE;
}

uint8_t pin_config_role_opt(pin_role_t role)
{
    uint8_t i;

    for (i = 0u; i < s_count; ++i) {
        if (s_table[i].role == (uint8_t)role) {
            return s_table[i].role_opt;
        }
    }
    return 0u;
}

bool pin_config_role_present(pin_role_t role)
{
    return pin_config_role_pin(role) != PIN_MAP_ID_NONE;
}

void pin_config_snapshot(uint32_t *levels, uint32_t *valid)
{
    uint32_t level_bits = 0uL;
    uint32_t valid_bits = 0uL;
    uint8_t i;

    if (s_gpio != NULL && s_gpio->read != NULL) {
        for (i = 0u; i < s_count; ++i) {
            uint8_t pin_id = s_table[i].pin_id;

            valid_bits |= (1uL << pin_id);
            if (s_gpio->read(pin_id)) {
                level_bits |= (1uL << pin_id);
            }
        }
    }
    g_pin_dbg_levels = level_bits;
    g_pin_dbg_valid = valid_bits;
        /*
     * 两个指针都可以传 NULL：STATUS 只要电平，
     * GET_PIN_STATE 的应答两张都要。
     */
    if (levels != NULL) {
        *levels = level_bits;
    }
    if (valid != NULL) {
        *valid = valid_bits;
    }
}

uint8_t pin_config_last_error(void)
{
    return s_last_error;
}
