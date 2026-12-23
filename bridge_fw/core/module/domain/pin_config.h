/**
  ******************************************************************************
  * @file    pin_config.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   板级引脚配置（profile）对外接口：表的下发、持久化、复位及按角色查询引脚。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组领域层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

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

/**
  * @fn      pin_config_init
  * @brief   读入已持久化的表（没有则用编译期默认表）并作用到硬件。
  * @param   gpio: 注入的 GPIO 硬件操作接口
  * @retval  None
  */
void pin_config_init(const hal_gpio_ops_t *gpio);

/**
  * @fn      pin_config_set_table
  * @brief   用 count 条线上格式条目整体替换当前表并立即作用到硬件。
  * @param   entries: 线上格式的条目字节流（每条 PIN_MAP_ENTRY_BYTES 字节）
  * @param   count: 条目个数（1..PIN_MAP_MAX_ENTRIES）
  * @retval  true: 校验通过并已作用到硬件；false: 任一非法（原表保持不变）
  * @note    只改 RAM——在 pin_config_commit() 之前不会写 flash，
  *          所以主控可以先试一张表、用状态快照验证，确认无误再固化。
  *          第一个出错的条目下标通过 pin_config_last_error() 报出。
  */
bool pin_config_set_table(const uint8_t *entries, uint8_t count);

/**
  * @fn      pin_config_commit
  * @brief   持久化当前表。内容与已存记录一致时跳过这次 flash 擦写。
  * @param   None
  * @retval  true: 已持久化（或无需写入）；false: 写入失败
  */
bool pin_config_commit(void);

/**
  * @fn      pin_config_reset_defaults
  * @brief   恢复编译期默认表并持久化（配错表之后的保命出口）。
  * @param   None
  * @retval  true: 已恢复并持久化；false: 应用硬件或写入 Flash 失败
  */
bool pin_config_reset_defaults(void);

/**
  * @fn      pin_config_count
  * @brief   获取当前生效表的条目个数。
  * @param   None
  * @retval  条目个数
  */
uint8_t pin_config_count(void);

/**
  * @fn      pin_config_entry
  * @brief   按索引读取当前生效表中的一条条目。
  * @param   index: 条目下标
  * @retval  条目指针；下标越界时返回 NULL
  */
const pin_entry_t *pin_config_entry(uint8_t index);

/**
  * @fn      pin_config_profile_tag
  * @brief   获取当前实际作用在硬件上的那张表的指纹。
  * @param   None
  * @retval  表的线上格式指纹（CRC-8）
  * @note    随 STATUS 上报（载荷第 18 字节），主控拿它和自己想要的表比对，
  *          不一致就重推一次 —— 这正是「RF 重启过」「模块是别的产品拆过来的」
  *          「COMMIT 根本没落地」这几种情况能自愈的原因。
  */
uint8_t pin_config_profile_tag(void);

/**
  * @fn      pin_config_role_pin
  * @brief   查询绑定到指定角色的引脚号。
  * @param   role: 引脚角色
  * @retval  引脚号；本产品没有该角色时返回 PIN_MAP_ID_NONE
  */
uint8_t pin_config_role_pin(pin_role_t role);

/**
  * @fn      pin_config_role_opt
  * @brief   查询指定角色的角色选项字节（有效电平／ADC 通道）。
  * @param   role: 引脚角色
  * @retval  角色选项字节；角色缺失时为 0
  */
uint8_t pin_config_role_opt(pin_role_t role);

/**
  * @fn      pin_config_role_present
  * @brief   判断当前表里是否声明了指定角色。
  * @param   role: 引脚角色
  * @retval  true: 角色存在；false: 角色缺失
  */
bool pin_config_role_present(pin_role_t role);

/**
  * @fn      pin_config_snapshot
  * @brief   把所有已配置的脚读成电平位图与有效位图。
  * @param   levels: 输出电平位图，bit = pin_id，该脚读为高时置位（可传 NULL）
  * @param   valid: 输出有效位图，bit = pin_id，该脚在表里且可读时置位（可传 NULL）
  * @retval  None
  * @note    两张位图必须分开：未配置的脚读出来可能是任何值，
  *          没有掩码主控就无法区分「低电平」和「这个脚没接」。
  *          只需要其中一张时另一个指针可以传 NULL
  *          （STATUS 只带电平；GET_PIN_STATE 两张都带）。
  */
void pin_config_snapshot(uint32_t *levels, uint32_t *valid);

/**
  * @fn      pin_config_last_error
  * @brief   查询上一次 set_table() 失败时出错的条目下标。
  * @param   None
  * @retval  出错条目下标；未出错时为 0xFF
  */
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
