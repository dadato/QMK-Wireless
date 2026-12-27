#pragma once
#include <stdbool.h>
#include <stdint.h>

/* 主机侧测试桩：仅提供 wb_kbd/wb_session 用到的最小字段。 */
typedef struct {
    struct {
        bool pressed;
    } event;
} keyrecord_t;

void clear_keyboard(void);
