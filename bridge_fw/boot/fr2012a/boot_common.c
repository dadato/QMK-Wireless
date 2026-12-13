#include <string.h>
#include <stddef.h>
#include "boot_common.h"
#include "bridge_types.h"
#include "bridge_crc16.h"
#include "plf.h"
#include "jump_table.h"
#include "driver_flash.h"

#define META_MAGIC  0x46524254u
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
static bool s_receiving, s_failed;
static uint8_t s_buffer[256] __attribute__((aligned(4)));

static uint16_t crc_bytes(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint16_t crc = 0xFFFFu;
    while (len--) crc = bridge_crc16_update(crc, *p++);
    return crc;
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
        if (r.magic != META_MAGIC || r.magic2 != META_MAGIC2 || r.commit != META_COMMIT ||
            r.total_inverse != ~r.total || r.image_crc > 0xFFFFu ||
            r.check != crc_bytes(&r, offsetof(boot_record_t, check)) ||
            (r.state != META_VALID && r.state != META_READY && r.state != META_REQUEST) ||
            (!total_valid(r.total) && !(r.total == 0u && r.state != META_READY))) continue;
        if (!found || (int32_t)(r.sequence - last->sequence) > 0) {
            *last = r;
            *current_sector = sector;
            found = 1;
        }
    }
    return found;
}

static int record_write(uint32_t state, uint32_t total, uint16_t crc)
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
    r.check = crc_bytes(&r, offsetof(boot_record_t, check));
    r.magic2 = META_MAGIC2;
    r.commit = META_COMMIT;
    /* Old complete commit is retained even after success, until a subsequent
     * write recycles it. No erase of the authoritative READY is ever needed. */
    if (flash_erase(target, FR_BOOT_SECTOR_SIZE) ||
        flash_write(target, offsetof(boot_record_t, commit), (uint8_t *)&r) ||
        flash_write(target + offsetof(boot_record_t, commit), 4u, (uint8_t *)&r.commit) ||
        flash_read(target, sizeof(verify), (uint8_t *)&verify) ||
        memcmp(&r, &verify, sizeof(r))) return BRIDGE_ERR_IO;
    return BRIDGE_OK;
}

static bool structure_valid(uint32_t offset, uint32_t total)
{
    struct jump_table_t table;
    uint32_t entry, sp;
    if (!total_valid(total) || flash_read(offset, sizeof(table), (uint8_t *)&table)) return false;
    entry = (uint32_t)table.entry;
    sp = (uint32_t)table.stack_top_address;
    return table.image_type == IMAGE_TYPE_APP && table.checkword == JUMP_TABLE_CHECKWORD &&
           (entry & 1u) && (entry & ~1u) >= FR_BOOT_APP_ADDRESS + sizeof(table) &&
           (entry & ~1u) < FR_BOOT_APP_ADDRESS + total &&
           sp > FR_BOOT_RAM_BASE && sp <= FR_BOOT_RAM_END && !(sp & 7u);
}

static int flash_crc(uint32_t offset, uint32_t total, uint16_t *out)
{
    uint16_t crc = 0xFFFFu;
    uint32_t n, i;
    while (total) {
        n = total > sizeof(s_buffer) ? sizeof(s_buffer) : total;
        if (flash_read(offset, n, s_buffer)) return BRIDGE_ERR_IO;
        for (i = 0; i < n; ++i) crc = bridge_crc16_update(crc, s_buffer[i]);
        total -= n;
        offset += n;
    }
    *out = crc;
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
        if (flash_erase(FR_BOOT_STAGE_OFFSET + s_erased, FR_BOOT_SECTOR_SIZE)) goto io_error;
        s_erased += FR_BOOT_SECTOR_SIZE;
    }
    while (len) {
        n = len > sizeof(s_buffer) ? sizeof(s_buffer) : len;
        memcpy(s_buffer, data, n);
        if (flash_write(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) ||
            flash_read(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) || memcmp(data, s_buffer, n)) goto io_error;
        data += n; off += n; len -= n;
        s_written += n;
    }
    return BRIDGE_OK;
io_error:
    s_failed = true;
    return BRIDGE_ERR_IO;
}

int fr_boot_finish(uint16_t crc)
{
    uint16_t actual;
    int rc;
    if (!s_receiving || s_failed || s_written != s_total) return BRIDGE_ERR_STATE;
    if (!structure_valid(FR_BOOT_STAGE_OFFSET, s_total)) return BRIDGE_ERR_PARAM;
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
    if (rc && r.state == META_REQUEST) return record_write(META_VALID, r.total, (uint16_t)r.image_crc);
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
    return record_write(META_REQUEST, r.total, (uint16_t)r.image_crc);
}

bool fr_boot_requested(void)
{
    boot_record_t r;
    uint32_t slot;
    bool blank;
    return record_read(&r, &slot, &blank) > 0 && r.state == META_REQUEST;
}

bool fr_boot_app_valid(void)
{
    boot_record_t r;
    uint32_t slot;
    uint16_t crc;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0 || (!rc && !blank) || (rc && r.state == META_READY)) return false;
    if (!structure_valid(FR_BOOT_APP_OFFSET, r.total ? r.total : FR_BOOT_APP_SIZE)) return false;
    return !r.total || (!flash_crc(FR_BOOT_APP_OFFSET, r.total, &crc) && crc == r.image_crc);
}

int fr_boot_copy(void)
{
    boot_record_t r;
    uint32_t slot, sector, off, n;
    uint16_t crc;
    bool blank;
    int rc = record_read(&r, &slot, &blank);
    if (rc < 0) return rc;
    if (!rc || r.state != META_READY) return BRIDGE_OK;
    if (!structure_valid(FR_BOOT_STAGE_OFFSET, r.total)) return BRIDGE_ERR_PARAM;
    rc = flash_crc(FR_BOOT_STAGE_OFFSET, r.total, &crc);
    if (rc) return rc;
    if (crc != r.image_crc) return BRIDGE_ERR_CRC;
    /* READY stays untouched until every APP sector (including stale tail) is
     * erased/copied. A reset anywhere repeats safely using immutable Stage. */
    for (sector = 0; sector < FR_BOOT_APP_SIZE; sector += FR_BOOT_SECTOR_SIZE) {
        if (flash_erase(FR_BOOT_APP_OFFSET + sector, FR_BOOT_SECTOR_SIZE)) return BRIDGE_ERR_IO;
        for (off = sector; off < sector + FR_BOOT_SECTOR_SIZE && off < r.total; off += n) {
            n = r.total - off;
            if (n > sizeof(s_buffer)) n = sizeof(s_buffer);
            if (flash_read(FR_BOOT_STAGE_OFFSET + off, n, s_buffer) ||
                flash_write(FR_BOOT_APP_OFFSET + off, n, s_buffer)) return BRIDGE_ERR_IO;
        }
    }
    rc = flash_crc(FR_BOOT_APP_OFFSET, r.total, &crc);
    if (rc) return rc;
    if (crc != r.image_crc || !structure_valid(FR_BOOT_APP_OFFSET, r.total)) return BRIDGE_ERR_CRC;
    return record_write(META_VALID, r.total, crc);
}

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
    NVIC_SystemReset();
    for (;;) {}
}

uint32_t fr_boot_written(void)
{
    return s_written;
}
