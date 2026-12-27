#pragma once
#include <stdint.h>
typedef struct { uint8_t report_id, mods, reserved, keys[6]; } report_keyboard_t;
typedef struct { uint8_t report_id, mods, bits[30]; } report_nkro_t;
typedef struct { uint8_t report_id; uint16_t usage; } report_extra_t;
typedef struct { uint8_t buttons; int8_t x, y, v, h; } report_mouse_t;
#define REPORT_ID_CONSUMER 3u
#define REPORT_ID_SYSTEM 4u
