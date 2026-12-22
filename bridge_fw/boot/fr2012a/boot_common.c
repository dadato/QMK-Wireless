#include <string.h>
#include <stddef.h>
#include "boot_common.h"
#include "bridge_types.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_flash.h"
#include "driver_pmu.h"

/* v0.3: OTA镜像、元数据记录与v3帧统一使用标准CRC32。旧v0.2魔数记录只用于安全迁移忽略。 */
#define META_MAGIC  0x46524333u
#define META_MAGIC_LEGACY 0x46524254u
#define META_MAGIC2 0xB9ADBDABu
#define META_COMMIT 0x51AC17EDu
#define META_VALID  1u
#define META_READY  2u
#define META_REQUEST 3u

typedef struct {
    uint32_t magic, state, total, image_crc, total_inverse, sequence, check, magic2, commit;
} boot_record_t;

typedef char jump_table_size_check[(sizeof(struct jump_table_t) == 100u) ? 1 : -1];
typedef char entry_offset_check[(offsetof(struct jump_table_t, entry) == 0xCu) ? 1 : -1];
typedef char stack_offset_check[(offsetof(struct jump_table_t, stack_top_address) == 0x14u) ? 1 : -1];
typedef char jump_ram_check[(FR_BOOT_JUMP_RAM + sizeof(struct jump_table_t) < 0x11001000u) ? 1 : -1];

static uint32_t s_total, s_written, s_erased;
static bool s_receiving, s_failed, s_copying;

__attribute__((section("ram_code"))) uint8_t app_get_ota_state(void)
{
    return s_copying;
}
static uint8_t s_buffer[256] __attribute__((aligned(4)));

/* 与v3帧相同的反射CRC32：poly 0xEDB88320, init 0xFFFFFFFF, xorout 0xFFFFFFFF。 */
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

static uint32_t crc32_bytes(const void *data, uint32_t len)
{
    return crc32_update(0xFFFFFFFFu, (const uint8_t *)data, len) ^ 0xFFFFFFFFu;
}

static bool total_valid(uint32_t total)
{
    return total >= sizeof(struct jump_table_t) && total <= FR_BOOT_APP_SIZE && !(total & 3u);
}

/* Two alternating sectors, one record per sector. Never erase the newest
 * committed record: READY/REQUEST survive every erase/program interruption.
 * The other (older or torn) sector is recycled before writing the next record.
 * Sequence and all state/image fields are protected by the record CRC. */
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
        if (r.magic != META_MAGIC || r.magic2 != META_MAGIC2 || r.commit != META_COMMIT ||
            r.total_inverse != ~r.total ||
            r.check != crc32_bytes(&r, offsetof(boot_record_t, check)) ||
            (r.state != META_VALID && r.state != META_READY && r.state != META_REQUEST) ||
            (!total_valid(r.total) && !(r.total == 0u && r.state != META_READY))) continue;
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
    if (!flash_erase(target, FR_BOOT_SECTOR_SIZE) ||
        !flash_write(target, offsetof(boot_record_t, commit), (uint8_t *)&r) ||
        !flash_write(target + offsetof(boot_record_t, commit), 4u, (uint8_t *)&r.commit) ||
        flash_read(target, sizeof(verify), (uint8_t *)&verify) ||
        memcmp(&r, &verify, sizeof(r))) return BRIDGE_ERR_IO;
    return BRIDGE_OK;
}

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

int fr_boot_write(uint32_t off, const uint8_t *data, uint32_t len)
{
    uint32_t n;
    if (!s_receiving || s_failed) return BRIDGE_ERR_STATE;
    if (!data || !len || (off & 3u) || (len & 3u) || off > s_total || len > s_total - off)
        return BRIDGE_ERR_PARAM;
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
    while (s_erased < off + len) {
        if (!flash_erase(FR_BOOT_STAGE_OFFSET + s_erased, FR_BOOT_SECTOR_SIZE)) goto io_error;
        s_erased += FR_BOOT_SECTOR_SIZE;
    }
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

bool fr_boot_requested(void)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    return rc < 0 || (rc > 0 && r.state == META_REQUEST);
}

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

#ifdef FR_BOOT_HOST_TEST
void fr_boot_jump_app(void) {}
void fr_boot_run(void) { (void)fr_boot_copy(); }
void fr_boot_reset(void) {}
#else
#if defined(__CC_ARM)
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
__attribute__((naked, noreturn)) static void fr_boot_handoff(uint32_t sp __attribute__((unused)), uint32_t entry __attribute__((unused)))
{
    __asm volatile("msr msp, r0\n movs r0, #0\n movs r2, #0\n msr control, r2\n msr basepri, r2\n isb\n blx r1\n 1: b 1b\n");
}
#endif

void fr_boot_jump_app(void)
{
    uint32_t entry, sp, i;
    if (!fr_boot_app_valid()) return;
    __disable_irq();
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

void fr_boot_run(void)
{
    if (fr_boot_copy() != BRIDGE_OK || fr_boot_requested()) return;
    fr_boot_jump_app();
}

void fr_boot_reset(void)
{
    uint8_t v;
    /* FR2012A 的 NVIC_SystemReset 不会重启整机；使用 PMU 看门狗超时触发系统复位。 */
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

uint32_t fr_boot_written(void)
{
    return s_written;
}

/* ======================= 统一 BOOT v3 协议服务 ======================= */

#define FR_BOOT_RX_RING_SIZE 256u
#define FR_BOOT_PARSE_BUF_SIZE (FR_BOOT_MAX_FRAME + 8u)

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

static uint32_t boot_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t boot_crc32(const uint8_t *data, uint32_t len)
{
    return crc32_bytes(data, len);
}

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

static void boot_send_ack(uint8_t seq, uint8_t status)
{
    uint8_t payload[3];
    payload[0] = FR_BOOT_TYPE_COMMAND;
    payload[1] = seq;
    payload[2] = status;
    boot_send_frame(FR_BOOT_TYPE_ACK, seq, payload, sizeof(payload));
}

static void boot_dispatch(uint8_t type, uint8_t seq, const uint8_t *payload, uint8_t len)
{
    uint8_t cmd, param_len, status;
    const uint8_t *params;
    int rc = BRIDGE_OK;

    if (type != FR_BOOT_TYPE_COMMAND) {
        return;
    }
    if (len < 2u || payload[1] != (uint8_t)(len - 2u)) {
        boot_send_ack(seq, FR_BOOT_ERR_BAD_LENGTH);
        return;
    }
    cmd = payload[0];
    param_len = payload[1];
    params = &payload[2];

    switch (cmd) {
    case FR_BOOT_CMD_GET_STATUS: {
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
        if (i > 0u) {
            memmove(s_parse_buf, &s_parse_buf[i], s_parse_len - i);
            s_parse_len = (uint16_t)(s_parse_len - i);
        }
        if (s_parse_len < 6u) {
            return;
        }
        if (s_parse_buf[2] != FR_BOOT_PROTO_VERSION || s_parse_buf[5] > 64u) {
            memmove(s_parse_buf, &s_parse_buf[1], --s_parse_len);
            continue;
        }
        total = (uint16_t)(10u + s_parse_buf[5]);
        if (s_parse_len < total) {
            return;
        }
        if (boot_crc32(&s_parse_buf[2], (uint32_t)s_parse_buf[5] + 4u) !=
            boot_rd32(&s_parse_buf[6u + s_parse_buf[5]])) {
            memmove(s_parse_buf, &s_parse_buf[1], --s_parse_len);
            continue;
        }
        boot_dispatch(s_parse_buf[3], s_parse_buf[4], &s_parse_buf[6], s_parse_buf[5]);
        memmove(s_parse_buf, &s_parse_buf[total], s_parse_len - total);
        s_parse_len = (uint16_t)(s_parse_len - total);
        if (s_parse_len == 0u) {
            return;
        }
    }
}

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
    __DMB();
    s_rx_head = head;
}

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

bool fr_boot_service_take_reset(void)
{
    if (!s_session_reset_pending) {
        return false;
    }
    s_session_reset_pending = false;
    return true;
}
