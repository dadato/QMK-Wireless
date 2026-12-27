#pragma once
#include <stdint.h>
typedef uint32_t ioline_t;
typedef struct { uint32_t speed, cr1, cr2, cr3; } SerialConfig;
extern int SD1;
#define USART_CR2_STOP1_BITS 0u
#define PAL_MODE_ALTERNATE(value) (value)
#define PAL_SK32_OSPEED_MID 0u
void sdStart(void *driver, const SerialConfig *config);
void sdStop(void *driver);
int sdGetTimeout(void *driver, uint32_t timeout);
#define PAL_NOLINE 0u
#define PAL_MODE_INPUT_PULLDOWN 1u
#define PAL_MODE_INPUT_ANALOG 3u
#define PAL_MODE_OUTPUT_PUSHPULL 2u
static inline int palReadLine(ioline_t line) { (void)line; return 0; }
static inline void palSetLineMode(ioline_t line, uint32_t mode) { (void)line; (void)mode; }
static inline void palSetLine(ioline_t line) { (void)line; }
static inline void palClearLine(ioline_t line) { (void)line; }
