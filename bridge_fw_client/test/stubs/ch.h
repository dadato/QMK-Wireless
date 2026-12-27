#pragma once
#include <stddef.h>
#include <stdint.h>
typedef int msg_t;
#define TIME_I2MS(value) (value)
#define TIME_MS2I(value) (value)
#define Q_TIMEOUT (-1)
uint32_t chVTGetSystemTime(void);
void chThdSleep(uint32_t ms);
size_t chnWriteTimeout(void *driver, const uint8_t *data, size_t len, uint32_t timeout);
