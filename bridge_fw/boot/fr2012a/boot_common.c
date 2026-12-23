/**
  ******************************************************************************
  * @file    boot_common.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   BOOT 核心实现：OTA 镜像暂存/校验/搬运、元数据双扇区记录，
  *          以及接收器 USB 与模组 UART 共用的 v3 协议解析与命令分发。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的常驻 BOOT 程序。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include <string.h>
#include <stddef.h>
#include "boot_common.h"
#include "bridge_types.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_flash.h"
#include "driver_pmu.h"

/* ------------------------------ 元数据魔数与状态定义 ------------------------------ */

/* v0.3: OTA镜像、元数据记录与v3帧统一使用标准CRC32。旧v0.2魔数记录只用于安全迁移忽略。 */
#define META_MAGIC  0x46524333u
#define META_MAGIC_LEGACY 0x46524254u
#define META_MAGIC2 0xB9ADBDABu
#define META_COMMIT 0x51AC17EDu
#define META_VALID  1u
#define META_READY  2u
#define META_REQUEST 3u

/* ------------------------------ 元数据记录结构 ------------------------------ */

/* 一条记录描述一次升级事务：state 表示事务阶段，total/image_crc 描述镜像，
 * check 覆盖本结构 check 之前的全部字段，magic2/commit 作为写完成标志单独补写。 */
typedef struct {
    uint32_t magic, state, total, image_crc, total_inverse, sequence, check, magic2, commit;
} boot_record_t;

/* 编译期断言：跳转表结构与 APP 约定的偏移必须完全一致，否则搬运/跳转必然踩错地址。 */
typedef char jump_table_size_check[(sizeof(struct jump_table_t) == 100u) ? 1 : -1];
typedef char entry_offset_check[(offsetof(struct jump_table_t, entry) == 0xCu) ? 1 : -1];
typedef char stack_offset_check[(offsetof(struct jump_table_t, stack_top_address) == 0x14u) ? 1 : -1];
typedef char jump_ram_check[(FR_BOOT_JUMP_RAM + sizeof(struct jump_table_t) < 0x11001000u) ? 1 : -1];

/* ------------------------------ 内部变量区 ------------------------------ */

/* s_written/s_erased 跟随本次会话的写入进度，用于顺序写与增量擦除； */
/* s_receiving 表示会话进行中，s_failed 表示发生过 IO 错误，s_copying 供 APP 查询搬运状态。 */
static uint32_t s_total, s_written, s_erased;
static bool s_receiving, s_failed, s_copying;

/**
  * @fn      app_get_ota_state
  * @brief   向 APP 报告当前是否正处于镜像搬运阶段。
  * @param   None
  * @retval  非 0 表示 BOOT 正在搬运镜像
  * @note    放在 ram_code 段，跳转 APP 后该函数仍可被调用。
  */
__attribute__((section("ram_code"))) uint8_t app_get_ota_state(void)
{
    return s_copying;
}
/* 搬运/校验用的 4 字节对齐中间缓冲，按扇区大小分块减少栈与 RAM 占用。 */
static uint8_t s_buffer[256] __attribute__((aligned(4)));

/* ------------------------------ CRC32 计算 ------------------------------ */

/* 与v3帧相同的反射CRC32：poly 0xEDB88320, init 0xFFFFFFFF, xorout 0xFFFFFFFF。 */
/**
  * @fn      crc32_update
  * @brief   按反射 CRC32 算法增量累加一段数据的校验值。
  * @param   crc: 上一段的 CRC 中间值（首段传 0xFFFFFFFF）
  * @param   data: 待计算数据
  * @param   len: 数据长度（字节）
  * @retval  累加后的 CRC 中间值（未做最终异或）
  */
static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t len)
{
    uint32_t i, bit;
    for (i = 0; i < len; ++i) {
        crc ^= data[i];
        for (bit = 0; bit < 8u; ++bit) {
            crc = (crc >> 1) ^ ((crc & 1u) ? 0xEDB88320u : 0u);
        }
    }
    return crc;
}

/**
  * @fn      crc32_bytes
  * @brief   计算一段内存块的标准 CRC32（含首尾异或），即协议与镜像使用的最终值。
  * @param   data: 待计算数据
  * @param   len: 数据长度（字节）
  * @retval  标准 CRC32 结果
  */
static uint32_t crc32_bytes(const void *data, uint32_t len)
{
    return crc32_update(0xFFFFFFFFu, (const uint8_t *)data, len) ^ 0xFFFFFFFFu;
}

/* ------------------------------ 参数校验 ------------------------------ */

/**
  * @fn      total_valid
  * @brief   检查主机下发的镜像总长度是否在合法范围内。
  * @param   total: 镜像总字节数
  * @retval  true 表示长度合法
  * @note    合法条件：不小于跳转表大小、不超过 APP 分区容量、且 4 字节对齐。
  */
static bool total_valid(uint32_t total)
{
    return total >= sizeof(struct jump_table_t) && total <= FR_BOOT_APP_SIZE && !(total & 3u);
}

/* ------------------------------ 元数据记录（双扇区） ------------------------------ */

/* Two alternating sectors, one record per sector. Never erase the newest
 * committed record: READY/REQUEST survive every erase/program interruption.
 * The other (older or torn) sector is recycled before writing the next record.
 * Sequence and all state/image fields are protected by the record CRC. */
/**
  * @fn      record_read
  * @brief   扫描两个元数据扇区，找出序号最新的那条有效记录。
  * @param   last: 输出参数，返回找到的最新记录
  * @param   current_sector: 输出参数，返回该记录所在扇区偏移
  * @param   blank: 输出参数，true 表示两个扇区全空（或仅剩旧版记录），允许回退到 APP 结构检查
  * @retval  记录条数；负数为 BRIDGE_ERR_* 错误码
  * @note    采用双扇区交替写入，任何擦写中断都至少保留一条完整的 READY/REQUEST 记录。
  */
static int record_read(boot_record_t *last, uint32_t *current_sector, bool *blank)
{
    boot_record_t r;
    uint32_t sector, off, i;
    uint32_t words[64];
    int found = 0;
    bool legacy_only = false;
    *blank = true;
    *current_sector = FR_BOOT_META_BACKUP_OFFSET;
    memset(last, 0, sizeof(*last));
    for (sector = FR_BOOT_META_BACKUP_OFFSET; sector <= FR_BOOT_META_OFFSET;
         sector += FR_BOOT_SECTOR_SIZE) {
        /* A completely blank pair alone permits initial APP structure fallback. */
        /* 逐块检查是否为空白扇区（全 0xFF），任何非空字节都说明该扇区被写过。 */
        for (off = 0; off < FR_BOOT_SECTOR_SIZE; off += sizeof(words)) {
            if (flash_read(sector + off, sizeof(words), (uint8_t *)words)) return BRIDGE_ERR_IO;
            for (i = 0; i < sizeof(words) / sizeof(words[0]); ++i)
                if (words[i] != 0xFFFFFFFFu) *blank = false;
        }
        if (flash_read(sector, sizeof(r), (uint8_t *)&r)) return BRIDGE_ERR_IO;
        if (r.magic == META_MAGIC_LEGACY && r.magic2 == META_MAGIC2 && r.commit == META_COMMIT) {
            /* v0.2 CRC16元数据：新BOOT不复用旧记录，仅将其视为空元数据走APP结构检查。 */
            legacy_only = true;
            continue;
        }
        /* 记录有效性：魔数/完成标志匹配、长度互补、记录 CRC 正确、状态码合法、长度合法。 */
        if (r.magic != META_MAGIC || r.magic2 != META_MAGIC2 || r.commit != META_COMMIT ||
            r.total_inverse != ~r.total ||
            r.check != crc32_bytes(&r, offsetof(boot_record_t, check)) ||
            (r.state != META_VALID && r.state != META_READY && r.state != META_REQUEST) ||
            (!total_valid(r.total) && !(r.total == 0u && r.state != META_READY))) continue;
        /* 用无符号差值比较序号，天然兼容序号回绕。 */
        if (!found || (int32_t)(r.sequence - last->sequence) > 0) {
            *last = r;
            *current_sector = sector;
            found = 1;
        }
    }
    if (!found && legacy_only) {
        /* 升级BOOT后旧记录位于双扇区之一；允许结构有效的APP直接启动，避免卡在BOOT。 */
        *blank = true;
    }
    return found;
}

/**
  * @fn      record_write
  * @brief   把一条新状态记录写入“非当前”的那个元数据扇区，实现双扇区交替。
  * @param   state: 事务状态（META_VALID / META_READY / META_REQUEST）
  * @param   total: 镜像总长度
  * @param   crc:   镜像 CRC32
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    写入后回读比对，失败按 IO 错误返回，调用方据此保留旧记录。
  */
static int record_write(uint32_t state, uint32_t total, uint32_t crc)
{
    boot_record_t old, r, verify;
    uint32_t current, target;
    bool blank;
    int rc = record_read(&old, &current, &blank);
    if (rc < 0) return rc;
    target = current == FR_BOOT_META_OFFSET ? FR_BOOT_META_BACKUP_OFFSET : FR_BOOT_META_OFFSET;
    r.magic = META_MAGIC;
    r.state = state;
    r.total = total;
    r.image_crc = crc;
    r.total_inverse = ~total;
    r.sequence = rc ? old.sequence + 1u : 1u;
    r.check = crc32_bytes(&r, offsetof(boot_record_t, check));
    r.magic2 = META_MAGIC2;
    r.commit = META_COMMIT;
    /* Old complete commit is retained even after success, until a subsequent
     * write recycles it. No erase of the authoritative READY is ever needed. */
    /* 先写除 commit 外的全部字段，再单独补写 commit，保证掉电时不会出现“半个有效记录”。 */
    if (!flash_erase(target, FR_BOOT_SECTOR_SIZE) ||
        !flash_write(target, offsetof(boot_record_t, commit), (uint8_t *)&r) ||
        !flash_write(target + offsetof(boot_record_t, commit), 4u, (uint8_t *)&r.commit) ||
        flash_read(target, sizeof(verify), (uint8_t *)&verify) ||
        memcmp(&r, &verify, sizeof(r))) return BRIDGE_ERR_IO;
    return BRIDGE_OK;
}

/* ------------------------------ APP 镜像校验 ------------------------------ */

/**
  * @fn      structure_check
  * @brief   校验指定偏移处的镜像开头是否为一份本板可运行的 APP 跳转表。
  * @param   offset: 镜像在 Flash 中的偏移
  * @param   total:  镜像总长度
  * @retval  BRIDGE_OK 表示结构合法，BRIDGE_ERR_PARAM/BRIDGE_ERR_IO 表示不合法
  * @note    校验项包括板型标签、镜像类型、校验字、入口地址范围（Thumb 位）与栈顶范围。
  */
static int structure_check(uint32_t offset, uint32_t total)
{
    struct jump_table_t table;
    uint32_t entry, sp;
    if (!total_valid(total)) return BRIDGE_ERR_PARAM;
    if (flash_read(offset, sizeof(table), (uint8_t *)&table)) return BRIDGE_ERR_IO;
    entry = (uint32_t)table.entry;
    sp = (uint32_t)table.stack_top_address;
    return (table.firmware_version & 0xFFFF0000u) == FR_BOOT_IMAGE_BOARD_TAG &&
           table.image_type == IMAGE_TYPE_APP && table.checkword == JUMP_TABLE_CHECKWORD &&
           (entry & 1u) && (entry & ~1u) >= FR_BOOT_APP_ADDRESS + sizeof(table) &&
           (entry & ~1u) < FR_BOOT_APP_ADDRESS + total &&
           sp > FR_BOOT_RAM_BASE && sp <= FR_BOOT_RAM_END && !(sp & 7u)
           ? BRIDGE_OK : BRIDGE_ERR_PARAM;
}

/**
  * @fn      flash_crc
  * @brief   分块读取 Flash 区域并计算其标准 CRC32。
  * @param   offset: 起始偏移
  * @param   total:  长度（字节）
  * @param   out:    输出参数，返回 CRC32 结果
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_IO
  * @note    按 s_buffer 大小分块读取，避免一次性占用大量 RAM。
  */
static int flash_crc(uint32_t offset, uint32_t total, uint32_t *out)
{
    uint32_t crc = 0xFFFFFFFFu;
    uint32_t n;
    while (total) {
        n = total > sizeof(s_buffer) ? sizeof(s_buffer) : total;
        if (flash_read(offset, n, s_buffer)) return BRIDGE_ERR_IO;
        crc = crc32_update(crc, s_buffer, n);
        total -= n;
        offset += n;
    }
    *out = crc ^ 0xFFFFFFFFu;
    return BRIDGE_OK;
}

/* ------------------------------ 升级会话（BEGIN/WRITE/FINISH/ABORT） ------------------------------ */

/**
  * @fn      fr_boot_begin
  * @brief   开始一次 OTA 会话，记录镜像总长度并清空写入进度。
  * @param   total: 镜像总字节数
  * @retval  BRIDGE_OK、BRIDGE_ERR_PARAM 或 BRIDGE_ERR_STATE
  * @note    若已存在 READY 记录（有待搬运的镜像）则拒绝新会话，避免覆盖待搬运数据。
  */
int fr_boot_begin(uint32_t total)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    int rc;
    if (!total_valid(total)) return BRIDGE_ERR_PARAM;
    rc = record_read(&r, &slot, &blank);
    if (rc < 0) return rc;
    if (rc && r.state == META_READY) return BRIDGE_ERR_STATE;
    s_total = total;
    s_written = s_erased = 0;
    s_failed = false;
    s_receiving = true;
    return BRIDGE_OK;
}

/**
  * @fn      fr_boot_write
  * @brief   把一段镜像数据顺序写入 Stage 分区（可重发已写过的区间）。
  * @param   off:  本段数据在镜像中的偏移，必须 4 字节对齐
  * @param   data: 数据指针
  * @param   len:  数据长度，必须 4 字节对齐
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    只允许顺序写入；已写区间接受重发但内容必须一致（用于应答丢失后的重试）。
  *          写入前按需增量擦除扇区，写入后回读比对，出错即置 s_failed 终止会话。
  */
int fr_boot_write(uint32_t off, const uint8_t *data, uint32_t len)
{
    uint32_t n;
    if (!s_receiving || s_failed) return BRIDGE_ERR_STATE;
    if (!data || !len || (off & 3u) || (len & 3u) || off > s_total || len > s_total - off)
        return BRIDGE_ERR_PARAM;
    /* 重发已写区间：仅做一致性比对，不重复擦写。 */
    if (off < s_written) {
        if (len > s_written - off) return BRIDGE_ERR_PARAM;
        while (len) {
            n = len > sizeof(s_buffer) ? sizeof(s_buffer) : len;
            if (flash_read(FR_BOOT_STAGE_OFFSET + off, n, s_buffer)) return BRIDGE_ERR_IO;
            if (memcmp(data, s_buffer, n)) return BRIDGE_ERR_PARAM;
            data += n; off += n; len -= n;
        }
        return BRIDGE_OK;
    }
    if (off != s_written) return BRIDGE_ERR_PARAM;
    /* 按 4KiB 扇区增量擦除，s_erased 记录已擦除到的位置以免重复擦写。 */
    while (s_erased < off + len) {
        if (!flash_erase(FR_BOOT_STAGE_OFFSET + s_erased, FR_BOOT_SECTOR_SIZE)) goto io_error;
        s_erased += FR_BOOT_SECTOR_SIZE;
    }
    /* 分块搬运并逐块回读校验，任何一步失败都跳转到 io_error 终止会话。 */
    while (len) {
        n = len > sizeof(s_buffer) ? sizeof(s_buffer) : len;
        memcpy(s_buffer, data, n);
        if (!flash_write(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) ||
            flash_read(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) || memcmp(data, s_buffer, n)) goto io_error;
        data += n; off += n; len -= n;
        s_written += n;
    }
    return BRIDGE_OK;
io_error:
    s_failed = true;
    return BRIDGE_ERR_IO;
}

/**
  * @fn      fr_boot_finish
  * @brief   结束 OTA 会话：校验 Stage 镜像结构与 CRC，成功后写入 READY 记录。
  * @param   crc: 主机期望的镜像 CRC32
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    只有全部数据写完且结构、CRC 均通过才落 READY，READY 一旦写入即代表待搬运。
  */
int fr_boot_finish(uint32_t crc)
{
    uint32_t actual;
    int rc;
    if (!s_receiving || s_failed || s_written != s_total) return BRIDGE_ERR_STATE;
    rc = structure_check(FR_BOOT_STAGE_OFFSET, s_total);
    if (rc) return rc;
    rc = flash_crc(FR_BOOT_STAGE_OFFSET, s_total, &actual);
    if (rc) return rc;
    if (actual != crc) return BRIDGE_ERR_CRC;
    rc = record_write(META_READY, s_total, crc);
    if (!rc) s_receiving = false;
    return rc;
}

/**
  * @fn      fr_boot_abort
  * @brief   中止当前 OTA 会话，并把元数据从 REQUEST 回退成 VALID。
  * @param   None
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    已提交的 READY 不可取消（APP 可能已被部分搬运），此时直接返回状态错误。
  */
int fr_boot_abort(void)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0) return rc;
    if (rc && r.state == META_READY) return BRIDGE_ERR_STATE;
    s_receiving = s_failed = false;
    if (rc && r.state == META_REQUEST) return record_write(META_VALID, r.total, r.image_crc);
    return BRIDGE_OK;
}

/**
  * @fn      fr_boot_request
  * @brief   持久化“下次启动停留在 BOOT”的请求标志。
  * @param   None
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    重复请求视为成功（幂等）；已有 READY 时拒绝，避免破坏待搬运状态。
  */
int fr_boot_request(void)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0) return rc;
    if (rc && r.state == META_READY) return BRIDGE_ERR_STATE;
    if (rc && r.state == META_REQUEST) return BRIDGE_OK;
    return record_write(META_REQUEST, r.total, r.image_crc);
}

/**
  * @fn      fr_boot_requested
  * @brief   查询是否存在“停留在 BOOT”的请求。
  * @param   None
  * @retval  true 表示需要停留在 BOOT
  * @note    元数据读取失败时按“需要停留”处理，宁可停在 BOOT 也不冒险跳转到未知 APP。
  */
bool fr_boot_requested(void)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    return rc < 0 || (rc > 0 && r.state == META_REQUEST);
}

/**
  * @fn      fr_boot_app_valid
  * @brief   判断 APP 分区当前是否存有一份完整可信的镜像。
  * @param   None
  * @retval  true 表示可以跳转运行
  * @note    有 READY 记录（Stage 待搬运）时一律视为 APP 不可用，避免跑旧镜像；
  *          元数据为空时退回结构检查，兼容 BOOT 升级后的既有设备。
  */
bool fr_boot_app_valid(void)
{
    boot_record_t r;
    uint32_t slot;
    uint32_t crc;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0 || (!rc && !blank) || (rc && r.state == META_READY)) return false;
    if (structure_check(FR_BOOT_APP_OFFSET, r.total ? r.total : FR_BOOT_APP_SIZE)) return false;
    return !r.total || (!flash_crc(FR_BOOT_APP_OFFSET, r.total, &crc) && crc == r.image_crc);
}

/**
  * @fn      fr_boot_copy
  * @brief   把 Stage 分区中已 READY 的镜像搬运到 APP 分区，并清理元数据状态。
  * @param   None
  * @retval  BRIDGE_OK 或 BRIDGE_ERR_* 错误码
  * @note    搬运前重复校验 Stage 的结构与 CRC；READY 记录直到搬运与复验全部完成才改写，
  *          因此任意时刻掉电都能用未被修改的 Stage 重新搬运。
  */
int fr_boot_copy(void)
{
    boot_record_t r;
    uint32_t slot, sector, off, n;
    uint32_t crc;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0) return rc;
    if (!rc || r.state != META_READY) return BRIDGE_OK;
    rc = structure_check(FR_BOOT_STAGE_OFFSET, r.total);
    if (rc) return rc;
    rc = flash_crc(FR_BOOT_STAGE_OFFSET, r.total, &crc);
    if (rc) return rc;
    if (crc != r.image_crc) return BRIDGE_ERR_CRC;
    /* READY stays untouched until every APP sector (including stale tail) is
     * erased/copied. A reset anywhere repeats safely using immutable Stage. */
    /* 逐扇区擦除并搬运：先擦再写，扇区内按缓冲大小分块；超出镜像长度的尾部同样擦除，
     * 防止旧镜像残留被误当作新镜像的一部分。 */
    s_copying = true;
    for (sector = 0; sector < FR_BOOT_APP_SIZE; sector += FR_BOOT_SECTOR_SIZE) {
        if (!flash_erase(FR_BOOT_APP_OFFSET + sector, FR_BOOT_SECTOR_SIZE)) goto copy_io_error;
        for (off = sector; off < sector + FR_BOOT_SECTOR_SIZE && off < r.total; off += n) {
            n = r.total - off;
            if (n > sizeof(s_buffer)) n = sizeof(s_buffer);
            if (flash_read(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) ||
                !flash_write(FR_BOOT_APP_OFFSET + off, n, s_buffer)) goto copy_io_error;
        }
    }
    s_copying = false;
    /* 搬运后复验 APP 的 CRC 与跳转表结构，双保险通过才把状态降级为 VALID。 */
    rc = flash_crc(FR_BOOT_APP_OFFSET, r.total, &crc);
    if (rc) return rc;
    if (crc != r.image_crc) return BRIDGE_ERR_CRC;
    rc = structure_check(FR_BOOT_APP_OFFSET, r.total);
    if (rc) return rc;
    return record_write(META_VALID, r.total, crc);
copy_io_error:
    s_copying = false;
    return BRIDGE_ERR_IO;
}

/* ------------------------------ 跳转 APP 与系统复位 ------------------------------ */

#ifdef FR_BOOT_HOST_TEST
/* 主机单元测试环境：跳转/复位在 PC 上不可执行，用空实现替换，仅保留搬运逻辑。 */
void fr_boot_jump_app(void) {}
void fr_boot_run(void) { (void)fr_boot_copy(); }
void fr_boot_reset(void) {}
#else
#if defined(__CC_ARM)
/**
  * @fn      fr_boot_handoff
  * @brief   ARMCC 下的跳转桩：切栈、清 CONTROL/BASEPRI 后跳到 APP 入口。
  * @param   sp:    APP 的初始栈顶
  * @param   entry: APP 复位向量（Thumb 地址）
  * @retval  None
  * @note    本函数不返回，APP 启动后会覆盖当前上下文。
  */
__asm void fr_boot_handoff(uint32_t sp, uint32_t entry)
{
    MSR MSP, r0
    MOVS r0, #0
    MOVS r2, #0
    MSR CONTROL, r2
    MSR BASEPRI, r2
    ISB
    BLX r1
halt
    B halt
}
#else
/**
  * @fn      fr_boot_handoff
  * @brief   GCC 下的跳转桩：与 ARMCC 版本等价，切栈并清除中断屏蔽后跳转。
  * @param   sp:    APP 的初始栈顶（未使用，通过 r0 传入汇编）
  * @param   entry: APP 复位向量（未使用，通过 r1 传入汇编）
  * @retval  None
  * @note    naked 函数，编译器不生成任何额外指令；本函数不返回。
  */
__attribute__((naked, noreturn)) static void fr_boot_handoff(uint32_t sp __attribute__((unused)), uint32_t entry __attribute__((unused)))
{
    __asm volatile("msr msp, r0\n movs r0, #0\n movs r2, #0\n msr control, r2\n msr basepri, r2\n isb\n blx r1\n 1: b 1b\n");
}
#endif

/**
  * @fn      fr_boot_jump_app
  * @brief   关闭所有中断与外设，把 APP 跳转表搬到固定 RAM 位置后移交控制权。
  * @param   None
  * @retval  None
  * @note    跳转表复制到 FR_BOOT_JUMP_RAM，是因为 APP 也按该地址读取入口与栈顶；
  *          APP 不可信时本函数直接返回，不做任何破坏性操作。
  */
void fr_boot_jump_app(void)
{
    uint32_t entry, sp, i;
    if (!fr_boot_app_valid()) return;
    __disable_irq();
    /* 停掉 SysTick 并清空全部中断使能/挂起位，避免 BOOT 的残留中断在 APP 中触发。 */
    SysTick->CTRL = 0;
    SysTick->LOAD = 0;
    SysTick->VAL = 0;
    for (i = 0; i < 8u; ++i) {
        NVIC->ICER[i] = 0xFFFFFFFFu;
        NVIC->ICPR[i] = 0xFFFFFFFFu;
    }
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
    memcpy((void *)FR_BOOT_JUMP_RAM, (const void *)FR_BOOT_APP_ADDRESS, sizeof(struct jump_table_t));
    entry = *(volatile uint32_t *)(FR_BOOT_JUMP_RAM + 0xCu);
    sp = *(volatile uint32_t *)(FR_BOOT_JUMP_RAM + 0x14u);
    __DSB();
    __ISB();
    /* APP SDK app_main initializes RAM vectors/VTOR and enables interrupts. */
    fr_boot_handoff(sp, entry);
}

/**
  * @fn      fr_boot_run
  * @brief   冷启动流程：尝试搬运 READY 镜像，无请求且 APP 有效时直接跳转。
  * @param   None
  * @retval  None
  * @note    搬运失败或存在升级请求时直接返回，由调用方进入 BOOT 升级模式。
  */
void fr_boot_run(void)
{
    if (fr_boot_copy() != BRIDGE_OK || fr_boot_requested()) return;
    fr_boot_jump_app();
}

/**
  * @fn      fr_boot_reset
  * @brief   触发整机复位，让设备重新走一遍 BOOT 启动流程。
  * @param   None
  * @retval  None
  * @note    本函数不返回。
  */
void fr_boot_reset(void)
{
    uint8_t v;
    /* FR2012A 的 NVIC_SystemReset 不会重启整机；使用 PMU 看门狗超时触发系统复位。 */
    /* 把看门狗计数器压到极小值并放开复位使能，等待其超时产生系统复位。 */
    ool_write(PMU_REG_WTD_CNT_0, 0x20u);
    ool_write(PMU_REG_WTD_CNT_1, 0u);
    ool_write(PMU_REG_WTD_CNT_2, 0u);
    ool_write(PMU_REG_WTD_TOUT_LEN, 1u);
    v = ool_read(PMU_REG_RST_CTRL);
    ool_write(PMU_REG_RST_CTRL, (uint8_t)(v & ~PMU_WTD_RST_DIS));
    v = ool_read(PMU_REG_WTD_CTRL);
    ool_write(PMU_REG_WTD_CTRL, (uint8_t)((v | PMU_WTD_CTRL_EN) & ~PMU_WDT_CTRL_IRQ_EN));
    v = ool_read(PMU_REG_PORTE_XOR_EN);
    ool_write(PMU_REG_PORTE_XOR_EN, (uint8_t)(v | 0x10u));
    for (;;) {}
}
#endif

/**
  * @fn      fr_boot_written
  * @brief   返回本次 OTA 会话已成功写入 Stage 的字节数。
  * @param   None
  * @retval  已写入字节数，供上层进度统计
  */
uint32_t fr_boot_written(void)
{
    return s_written;
}

/* ======================= 统一 BOOT v3 协议服务 ======================= */

/* ------------------------------ 协议服务内部变量区 ------------------------------ */

#define FR_BOOT_RX_RING_SIZE 256u
#define FR_BOOT_PARSE_BUF_SIZE (FR_BOOT_MAX_FRAME + 8u)

/* 中断只往环形缓冲塞字节，主循环再解析：解析过程涉及 Flash 擦写，不能放在中断里。 */
static uint8_t s_rx_ring[FR_BOOT_RX_RING_SIZE];
static volatile uint16_t s_rx_head, s_rx_tail;
static volatile bool s_rx_overflow;
static uint8_t s_parse_buf[FR_BOOT_PARSE_BUF_SIZE];
static uint16_t s_parse_len;
static fr_boot_tx_fn s_tx_fn;
static void *s_tx_owner;
static uint8_t s_service_role, s_service_chunk;
static bool s_session_active, s_session_completed, s_session_reset_pending;
static uint32_t s_session_crc;

/**
  * @fn      boot_rd32
  * @brief   按小端格式从字节流中取出 32 位整数。
  * @param   p: 指向至少 4 字节数据的指针
  * @retval  解析出的 32 位数值
  */
static uint32_t boot_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/**
  * @fn      boot_crc32
  * @brief   协议层使用的 CRC32 计算入口，转发到统一的 crc32_bytes。
  * @param   data: 数据指针
  * @param   len:  数据长度
  * @retval  标准 CRC32 结果
  * @note    保留独立封装便于解析路径统一调用同一实现。
  */
static uint32_t boot_crc32(const uint8_t *data, uint32_t len)
{
    return crc32_bytes(data, len);
}

/**
  * @fn      boot_status_for_rc
  * @brief   把内部 BRIDGE_ERR_* 返回码翻译成 v3 协议应答状态码。
  * @param   rc: 内部返回码
  * @retval  协议状态码 FR_BOOT_ERR_*
  * @note    未细分的错误统一映射为 LINK_UNAVAILABLE，避免主机收到未定义状态。
  */
static uint8_t boot_status_for_rc(int rc)
{
    switch (rc) {
    case BRIDGE_OK: return FR_BOOT_ERR_OK;
    case BRIDGE_ERR_CRC: return FR_BOOT_ERR_BAD_CRC;
    case BRIDGE_ERR_PARAM: return FR_BOOT_ERR_BAD_LENGTH;
    case BRIDGE_ERR_UNSUPPORTED: return FR_BOOT_ERR_UNKNOWN_TYPE;
    default: return FR_BOOT_ERR_LINK_UNAVAILABLE;
    }
}

/* ------------------------------ 帧发送 ------------------------------ */

/**
  * @fn      boot_send_frame
  * @brief   组一帧 v3 数据（帧头 + 负载 + CRC32）并通过注册的回调发出。
  * @param   type:    帧类型（STATUS/ACK 等）
  * @param   seq:     序号，与请求帧保持一致便于主机配对
  * @param   payload: 负载数据，可为 NULL（len 为 0 时）
  * @param   len:     负载长度，最大 64 字节
  * @retval  None
  * @note    CRC 覆盖 VERSION 到 PAYLOAD 全部字节，小端追加在帧尾。
  */
static void boot_send_frame(uint8_t type, uint8_t seq, const uint8_t *payload, uint8_t len)
{
    uint8_t raw[FR_BOOT_MAX_FRAME];
    uint32_t crc;
    uint16_t total;

    if (s_tx_fn == NULL || len > 64u) {
        return;
    }
    raw[0] = 0xD3u;
    raw[1] = 0x91u;
    raw[2] = FR_BOOT_PROTO_VERSION;
    raw[3] = type;
    raw[4] = seq;
    raw[5] = len;
    if (len != 0u && payload != NULL) {
        memcpy(&raw[6], payload, len);
    }
    crc = boot_crc32(&raw[2], (uint32_t)len + 4u);
    raw[6u + len] = (uint8_t)(crc & 0xFFu);
    raw[7u + len] = (uint8_t)((crc >> 8) & 0xFFu);
    raw[8u + len] = (uint8_t)((crc >> 16) & 0xFFu);
    raw[9u + len] = (uint8_t)((crc >> 24) & 0xFFu);
    total = (uint16_t)(10u + len);
    s_tx_fn(s_tx_owner, raw, total);
}

/**
  * @fn      boot_send_ack
  * @brief   回一帧 ACK，携带被应答命令的类型、序号与执行状态。
  * @param   seq:    对应请求帧的序号
  * @param   status: 执行结果状态码 FR_BOOT_ERR_*
  * @retval  None
  */
static void boot_send_ack(uint8_t seq, uint8_t status)
{
    uint8_t payload[3];
    payload[0] = FR_BOOT_TYPE_COMMAND;
    payload[1] = seq;
    payload[2] = status;
    boot_send_frame(FR_BOOT_TYPE_ACK, seq, payload, sizeof(payload));
}

/* ------------------------------ 命令分发 ------------------------------ */

/**
  * @fn      boot_dispatch
  * @brief   解析 COMMAND 帧负载并执行对应命令（查询状态、进入 BOOT、升级各阶段）。
  * @param   type:    帧类型，非 COMMAND 直接忽略
  * @param   seq:     请求序号，应答时原样带回
  * @param   payload: 负载，格式为 [cmd, param_len, params...]
  * @param   len:     负载长度
  * @retval  None
  * @note    所有命令都在末尾统一回 ACK；长度不符的命令以 BAD_LENGTH 拒绝，不触碰 Flash。
  */
static void boot_dispatch(uint8_t type, uint8_t seq, const uint8_t *payload, uint8_t len)
{
    uint8_t cmd, param_len, status;
    const uint8_t *params;
    int rc = BRIDGE_OK;

    if (type != FR_BOOT_TYPE_COMMAND) {
        return;
    }
    /* param_len 必须与实际剩余字节数一致，防止越界读取参数。 */
    if (len < 2u || payload[1] != (uint8_t)(len - 2u)) {
        boot_send_ack(seq, FR_BOOT_ERR_BAD_LENGTH);
        return;
    }
    cmd = payload[0];
    param_len = payload[1];
    params = &payload[2];

    switch (cmd) {
    case FR_BOOT_CMD_GET_STATUS: {
        /* 查询状态：先回 ACK，再单独发一帧 STATUS 携带 8 字节设备信息。 */
        uint8_t st[FR_BOOT_STATUS_PAYLOAD_LEN];
        if (param_len != 0u) {
            boot_send_ack(seq, FR_BOOT_ERR_BAD_LENGTH);
            return;
        }
        st[0] = FR_BOOT_STATUS_MODE;
        st[1] = s_service_role;
        st[2] = FR_BOOT_VERSION_MAJOR;
        st[3] = FR_BOOT_VERSION_MINOR;
        st[4] = FR_BOOT_VERSION_PATCH;
        st[5] = s_service_chunk;
        st[6] = fr_boot_app_valid() ? 1u : 0u;
        st[7] = FR_BOOT_LAYOUT_VERSION;
        boot_send_ack(seq, FR_BOOT_ERR_OK);
        boot_send_frame(FR_BOOT_TYPE_STATUS, seq, st, sizeof(st));
        return;
    }
    case FR_BOOT_CMD_ENTER_BOOT:
        if (param_len != 0u) {
            rc = BRIDGE_ERR_PARAM;
        } else {
            /* 已在 BOOT 中，幂等成功；不重复写请求标志或复位。 */
            rc = BRIDGE_OK;
        }
        break;
    case FR_BOOT_CMD_FW_BEGIN:
        /* 参数为 [total(4), image_crc(4)]，成功后进入数据接收阶段。 */
        if (param_len != 8u) {
            rc = BRIDGE_ERR_PARAM;
        } else {
            rc = fr_boot_begin(boot_rd32(params));
            if (rc == BRIDGE_OK) {
                s_session_crc = boot_rd32(&params[4]);
                s_session_active = true;
                s_session_completed = false;
            }
        }
        break;
    case FR_BOOT_CMD_FW_DATA:
        /* 参数为 [offset(4), data...]，数据长度受单帧上限约束。 */
        if (!s_session_active) {
            rc = BRIDGE_ERR_STATE;
        } else if (param_len <= 4u || param_len > (uint8_t)(s_service_chunk + 4u)) {
            rc = BRIDGE_ERR_PARAM;
        } else {
            rc = fr_boot_write(boot_rd32(params), &params[4],
                               (uint32_t)(param_len - 4u));
        }
        break;
    case FR_BOOT_CMD_FW_END:
        /* 收尾：校验并落 READY；完成后置复位请求，待主机取走 ACK 后再搬运/复位。 */
        if (param_len != 0u) {
            rc = BRIDGE_ERR_PARAM;
        } else if (s_session_completed) {
            rc = BRIDGE_OK;
        } else if (!s_session_active) {
            rc = BRIDGE_ERR_STATE;
        } else {
            rc = fr_boot_finish(s_session_crc);
            if (rc == BRIDGE_OK) {
                s_session_active = false;
                s_session_completed = true;
                s_session_reset_pending = true;
            }
        }
        break;
    case FR_BOOT_CMD_FW_ABORT:
        /* 中止会话；若 APP 仍然可用则顺带请求复位回到 APP。 */
        if (param_len != 0u) {
            rc = BRIDGE_ERR_PARAM;
        } else {
            rc = fr_boot_abort();
            if (rc == BRIDGE_OK) {
                s_session_active = false;
                if (fr_boot_app_valid()) {
                    s_session_reset_pending = true;
                }
            }
        }
        break;
    default:
        status = FR_BOOT_ERR_UNKNOWN_TYPE;
        boot_send_ack(seq, status);
        return;
    }

    status = boot_status_for_rc(rc);
    boot_send_ack(seq, status);
}

/* ------------------------------ 帧解析状态机 ------------------------------ */

/**
  * @fn      boot_parse_byte
  * @brief   逐字节喂入解析器，完成帧同步、长度检查、CRC 校验与命令分发。
  * @param   byte: 新收到的字节
  * @retval  None
  * @note    找不到帧头时只保留末尾的 0xD3，避免把半截帧头丢掉导致后续帧失步；
  *          版本或长度非法、CRC 错误的帧丢弃 1 字节后重新同步，不会阻塞后续数据。
  */
static void boot_parse_byte(uint8_t byte)
{
    uint16_t i, total;
    bool found;

    if (s_parse_len >= sizeof(s_parse_buf)) {
        s_parse_len = 0;
    }
    s_parse_buf[s_parse_len++] = byte;

    for (;;) {
        found = false;
        for (i = 0u; i + 1u < s_parse_len; ++i) {
            if (s_parse_buf[i] == 0xD3u && s_parse_buf[i + 1u] == 0x91u) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (s_parse_len > 0u && s_parse_buf[s_parse_len - 1u] == 0xD3u) {
                s_parse_buf[0] = 0xD3u;
                s_parse_len = 1u;
            } else {
                s_parse_len = 0u;
            }
            return;
        }
        /* 丢弃帧头之前的杂散字节，把窗口对齐到 0xD3 0x91。 */
        if (i > 0u) {
            memmove(s_parse_buf, &s_parse_buf[i], s_parse_len - i);
            s_parse_len = (uint16_t)(s_parse_len - i);
        }
        if (s_parse_len < 6u) {
            return;
        }
        /* 版本号或负载长度非法：丢 1 字节继续找下一个帧头。 */
        if (s_parse_buf[2] != FR_BOOT_PROTO_VERSION || s_parse_buf[5] > 64u) {
            memmove(s_parse_buf, &s_parse_buf[1], --s_parse_len);
            continue;
        }
        total = (uint16_t)(10u + s_parse_buf[5]);
        if (s_parse_len < total) {
            return;
        }
        /* CRC 覆盖 VERSION..PAYLOAD，校验失败同样丢 1 字节重同步。 */
        if (boot_crc32(&s_parse_buf[2], (uint32_t)s_parse_buf[5] + 4u) !=
            boot_rd32(&s_parse_buf[6u + s_parse_buf[5]])) {
            memmove(s_parse_buf, &s_parse_buf[1], --s_parse_len);
            continue;
        }
        boot_dispatch(s_parse_buf[3], s_parse_buf[4], &s_parse_buf[6], s_parse_buf[5]);
        /* 处理完一帧后把剩余字节前移，继续解析可能粘在后面的帧。 */
        memmove(s_parse_buf, &s_parse_buf[total], s_parse_len - total);
        s_parse_len = (uint16_t)(s_parse_len - total);
        if (s_parse_len == 0u) {
            return;
        }
    }
}

/* ------------------------------ 协议服务对外接口 ------------------------------ */

/**
  * @fn      fr_boot_service_init
  * @brief   初始化协议服务：保存发送回调、角色号、单帧数据上限并清空全部会话状态。
  * @param   tx:        帧发送回调（USB 或 UART 通道）
  * @param   owner:     回调透传的上下文指针，可为 NULL
  * @param   role_id:   本机角色（接收器/模组），用于 STATUS 上报
  * @param   chunk_max: 单帧可承载的镜像数据字节数
  * @retval  None
  */
void fr_boot_service_init(fr_boot_tx_fn tx, void *owner, uint8_t role_id, uint8_t chunk_max)
{
    s_tx_fn = tx;
    s_tx_owner = owner;
    s_service_role = role_id;
    s_service_chunk = chunk_max;
    s_rx_head = s_rx_tail = 0u;
    s_rx_overflow = false;
    s_parse_len = 0u;
    s_session_active = false;
    s_session_completed = false;
    s_session_reset_pending = false;
    s_session_crc = 0u;
}

/**
  * @fn      fr_boot_service_receive
  * @brief   中断上下文调用：把收到的字节压入环形缓冲区。
  * @param   data: 数据指针
  * @param   len:  数据长度
  * @retval  None
  * @note    只做入队，绝不在此擦写 Flash；缓冲区满时置溢出标志，由 poll 统一丢弃重同步。
  */
void fr_boot_service_receive(const uint8_t *data, uint16_t len)
{
    uint16_t head;
    uint16_t next;

    if (data == NULL || len == 0u) {
        return;
    }
    head = s_rx_head;
    while (len-- != 0u) {
        next = (uint16_t)((head + 1u) % FR_BOOT_RX_RING_SIZE);
        if (next == s_rx_tail) {
            s_rx_overflow = true;
            return;
        }
        s_rx_ring[head] = *data++;
        head = next;
    }
    /* 保证字节先落内存再更新头指针，避免中断与主循环看到半个写入。 */
    __DMB();
    s_rx_head = head;
}

/**
  * @fn      fr_boot_service_poll
  * @brief   主循环调用：取出环形缓冲中的字节逐个解析并执行命令。
  * @param   None
  * @retval  None
  * @note    发生溢出时整体丢弃已收内容并复位解析器，避免用残缺数据误触发 Flash 操作。
  */
void fr_boot_service_poll(void)
{
    uint8_t byte;

    if (s_rx_overflow) {
        s_rx_overflow = false;
        s_rx_tail = s_rx_head;
        s_parse_len = 0u;
    }
    while (s_rx_tail != s_rx_head) {
        byte = s_rx_ring[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1u) % FR_BOOT_RX_RING_SIZE);
        boot_parse_byte(byte);
    }
}

/**
  * @fn      fr_boot_service_take_reset
  * @brief   取走“本帧处理完成后需要复位/跳转”的请求标志。
  * @param   None
  * @retval  true 表示调用方应立即执行搬运/复位流程
  * @note    读取即清除，保证同一请求只被处理一次。
  */
bool fr_boot_service_take_reset(void)
{
    if (!s_session_reset_pending) {
        return false;
    }
    s_session_reset_pending = false;
    return true;
}
