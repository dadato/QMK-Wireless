/**
  ******************************************************************************
  * @file    layout.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   FR2012A 内部 Flash 分区布局与 BOOT 尺寸参数。
  *          BOOT/APP/Stage/元数据/NV 的偏移与容量全部集中在此，供 BOOT 与 APP 共用。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的常驻 BOOT 程序。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef FR_BOOT_LAYOUT_H
#define FR_BOOT_LAYOUT_H

/* ------------------------------ Flash 与 RAM 基础参数 ------------------------------ */

#define FR_BOOT_FLASH_BASE       0x10000000u
#define FR_BOOT_SIZE             0x00020000u
#define FR_BOOT_APP_OFFSET       0x00020000u
#define FR_BOOT_SECTOR_SIZE      0x00001000u
#define FR_BOOT_JUMP_RAM         0x110000A0u
#define FR_BOOT_RAM_BASE         0x11000000u
#define FR_BOOT_STACK_SIZE       0x800u

/* ------------------------------ 设备角色 ------------------------------ */

#define FR_BOOT_ROLE_DONGLE      1u
#define FR_BOOT_ROLE_MODULE      2u

/* ------------------------------ 角色相关分区布局 ------------------------------ */

/*
 * 角色布局由构建宏选择，核心升级实现 boot_common.c 共用同一份代码。
 * 接收器保持既有 176KiB APP/Stage 布局；模组使用 160KiB APP/Stage，
 * 元数据与产品记录从 0x70000 开始，避开 BLE 绑定区 0x7D000..0x7FFFF。
 */
#ifdef FR_BOOT_TARGET_MODULE
/* 模组角色：APP=160KiB，Stage 紧随其后；元数据与 NV 前移，避开 BLE 绑定区。 */
#define FR_BOOT_ROLE_ID          FR_BOOT_ROLE_MODULE
#define FR_BOOT_IMAGE_BOARD_TAG  (0x42000000u | ((uint32_t)FR_BOOT_ROLE_MODULE << 16))
#define FR_BOOT_APP_SIZE         0x00028000u
#define FR_BOOT_STAGE_OFFSET     0x00048000u
#define FR_BOOT_STAGE_SIZE       0x00028000u
#define FR_BOOT_META_BACKUP_OFFSET 0x00070000u
#define FR_BOOT_META_OFFSET      0x00071000u
#define FR_BOOT_NV_OFFSET        0x00072000u
#define FR_BOOT_RAM_END          0x1100E000u
#else
/* 接收器角色（默认）：APP=176KiB，元数据与 NV 放在 0x78000 之后。 */
#define FR_BOOT_ROLE_ID          FR_BOOT_ROLE_DONGLE
#define FR_BOOT_IMAGE_BOARD_TAG  (0x42000000u | ((uint32_t)FR_BOOT_ROLE_DONGLE << 16))
#define FR_BOOT_APP_SIZE         0x0002C000u
#define FR_BOOT_STAGE_OFFSET     0x0004C000u
#define FR_BOOT_STAGE_SIZE       0x0002C000u
#define FR_BOOT_META_BACKUP_OFFSET 0x00078000u
#define FR_BOOT_META_OFFSET      0x00079000u
#define FR_BOOT_NV_OFFSET        0x0007A000u
#define FR_BOOT_RAM_END          0x1100C000u
#endif

/* APP 绝对地址由 Flash 基址加偏移得到，供跳转表与结构校验使用。 */
#define FR_BOOT_APP_ADDRESS      (FR_BOOT_FLASH_BASE + FR_BOOT_APP_OFFSET)

/* ------------------------------ 布局一致性检查 ------------------------------ */

/* 编译期校验：APP 结束后必须紧跟 Stage，Stage 结束后必须紧跟元数据双扇区与 NV，
 * 且 Stage 容量与 APP 相同（升级镜像需容纳完整 APP），任何一处不符即编译失败。 */
#if FR_BOOT_APP_OFFSET + FR_BOOT_APP_SIZE != FR_BOOT_STAGE_OFFSET || \
    FR_BOOT_STAGE_SIZE != FR_BOOT_APP_SIZE || \
    FR_BOOT_STAGE_OFFSET + FR_BOOT_STAGE_SIZE != FR_BOOT_META_BACKUP_OFFSET || \
    FR_BOOT_META_BACKUP_OFFSET + FR_BOOT_SECTOR_SIZE != FR_BOOT_META_OFFSET || \
    FR_BOOT_META_OFFSET + FR_BOOT_SECTOR_SIZE != FR_BOOT_NV_OFFSET
#error Invalid FR2012A boot layout
#endif

#endif
