#ifndef PIN_CONFIG_H
#define PIN_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#include "hal_context.h"
#include "pin_map.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The board profile: which pin does what on THIS product.
 *
 * Everything product-specific about the RF's own wiring lives here as data, so
 * one image serves every board.  The host declares the table over the V2 link
 * (SET_PIN_CONFIG / COMMIT_PIN_CONFIG / RESET_PIN_CONFIG, see
 * refactor/docs/12_GPIO可配置化设计.md) and RF keeps a copy in flash so it also
 * comes up correctly on its own.
 */

/** 读入已持久化的表（没有则用编译期默认表）并作用到硬件。 */
void pin_config_init(const hal_gpio_ops_t *gpio);

/**
 * 用 @p count 条线上格式条目整体替换当前表并立即作用到硬件。
 *
 * 只改 RAM —— 在 pin_config_commit() 之前不会写 flash，
 * 所以主控可以先试一张表、用状态快照验证，确认无误再固化。
 * 任一条目非法时返回 false 并保持原表不变，
 * 第一个出错的条目下标通过 pin_config_last_error() 报出。
 */
bool pin_config_set_table(const uint8_t *entries, uint8_t count);

/** 持久化当前表。内容与已存记录一致时跳过这次 flash 擦写。 */
bool pin_config_commit(void);

/** 恢复编译期默认表并持久化（配错表之后的保命出口）。 */
bool pin_config_reset_defaults(void);

uint8_t pin_config_count(void);
const pin_entry_t *pin_config_entry(uint8_t index);

/**
 * 当前实际作用在硬件上的那张表的指纹。
 * 随 STATUS 上报（载荷第 18 字节），主控拿它和自己想要的表比对，
 * 不一致就重推一次 —— 这正是「RF 重启过」「模块是别的产品拆过来的」
 * 「COMMIT 根本没落地」这几种情况能自愈的原因。
 */
uint8_t pin_config_profile_tag(void);

/** 绑定到 @p role 的引脚；本产品没有该角色时返回 PIN_MAP_ID_NONE。 */
uint8_t pin_config_role_pin(pin_role_t role);
/** 角色选项字节（有效电平／ADC 通道）；角色缺失时为 0。 */
uint8_t pin_config_role_opt(pin_role_t role);
bool pin_config_role_present(pin_role_t role);

/**
 * 把所有已配置的脚读成一张位图。
 *   @p levels ：bit = pin_id，该脚读为高时置位。
 *   @p valid  ：bit = pin_id，该脚在表里且可读时置位。
 * 两张位图必须分开：未配置的脚读出来可能是任何值，
 * 没有掩码主控就无法区分「低电平」和「这个脚没接」。
 * 只需要其中一张时另一个指针可以传 NULL
 * （STATUS 只带电平；GET_PIN_STATE 两张都带）。
 */
void pin_config_snapshot(uint32_t *levels, uint32_t *valid);

/** 上一次 set_table() 失败在哪个条目，或 0xFF。 */
uint8_t pin_config_last_error(void);

/* 调试器可读的镜像变量（见 refactor/tools/jlink）。 */
extern volatile uint8_t g_pin_dbg_entries;
extern volatile uint8_t g_pin_dbg_apply_ok;
extern volatile uint8_t g_pin_dbg_apply_fail;
extern volatile uint8_t g_pin_dbg_rejected_index;
extern volatile uint8_t g_pin_dbg_commit_ok;
extern volatile uint8_t g_pin_dbg_commit_fail;
extern volatile uint8_t g_pin_dbg_loaded_from_flash;
extern volatile uint32_t g_pin_dbg_levels;
extern volatile uint32_t g_pin_dbg_valid;

#ifdef __cplusplus
}
#endif

#endif
