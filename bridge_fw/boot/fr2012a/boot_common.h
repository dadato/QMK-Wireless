#ifndef FR_BOOT_COMMON_H
#define FR_BOOT_COMMON_H

#include <stdint.h>
#include <stdbool.h>
#include "layout.h"

/* Return BRIDGE_OK or BRIDGE_ERR_* from bridge_types.h. Flash must be initialized.
 * BEGIN/WRITE are sequential, word aligned; FINISH validates and persists READY.
 * RUN retries READY copy from sector zero, then hands off if APP is valid.
 * REQUEST persists recovery mode; caller resets after sending its ACK.
 * ABORT cannot cancel a committed READY (APP may already be partially copied). */
int fr_boot_begin(uint32_t total);
int fr_boot_write(uint32_t off, const uint8_t *data, uint32_t len);
int fr_boot_finish(uint16_t crc);
int fr_boot_abort(void);
int fr_boot_request(void);
bool fr_boot_requested(void);
bool fr_boot_app_valid(void);
int fr_boot_copy(void);
void fr_boot_run(void);
void fr_boot_jump_app(void);
void fr_boot_reset(void);
uint32_t fr_boot_written(void);
/* Called by the USB OUT hook with raw AA55 bridge bytes, without report ID.
 * Enqueues only: flash/dispatch runs from user_main, never inside USB ISR. */
void fr_boot_usb_receive(const uint8_t *data, uint16_t len);

#endif
