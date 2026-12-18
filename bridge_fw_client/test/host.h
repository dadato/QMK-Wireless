#pragma once
#include "report.h"
typedef struct {
    uint8_t (*keyboard_leds)(void);
    void (*send_keyboard)(report_keyboard_t *);
    void (*send_nkro)(report_nkro_t *);
    void (*send_mouse)(report_mouse_t *);
    void (*send_extra)(report_extra_t *);
    void (*send_raw_hid)(uint8_t *, uint8_t);
} host_driver_t;
host_driver_t *host_get_driver(void);
void host_set_driver(host_driver_t *driver);
