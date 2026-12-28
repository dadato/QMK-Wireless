/* 无线HID报告的QMK主机驱动。
 *
 * 本文件只按逻辑报告类别（wb_hid_t）转发，不出现模组 report_id：
 * report_id 由模组驱动在编码时填入。
 */
#include <limits.h>
#include <string.h>

#include "wb_host.h"
#include "wb_types.h"
#include "wb_session.h"

#include "action.h"   /* clear_keyboard() */
#include "host.h"
#include "quantum/keycode_config.h"  /* keymap_config_t */
#include "report.h"
#ifdef RAW_ENABLE
#    include "raw_hid.h"
#endif

/* QMK定义的运行时配置，包含NKRO标志。 */
extern keymap_config_t keymap_config;

static bool s_wireless = false;
static bool s_startup;

/* 保存直连USB驱动及NKRO偏好，回到有线时恢复。 */
static host_driver_t *s_saved_driver = NULL;
static bool           s_saved_nkro   = false;

/* ------------------------------------------------------------------ */
/* 会话拒绝时保存报告；不在主机回调中等待ACK或循环重试。 */
/* 小SRAM板保留四项以容纳启动期间的短按，其余板保留八项。 */
#if defined(WB_TX_QUEUE_SIZE) && WB_TX_QUEUE_SIZE <= 8
#    define WB_HOST_FIFO_DEPTH 4u
#else
#    define WB_HOST_FIFO_DEPTH 8u
#endif
#define WB_HOST_FALLBACK_COUNT 5u

#ifndef WB_DIAG_STATS
#    define WB_DIAG_STATS 1
#endif
#if WB_DIAG_STATS
#    define WB_STAT_INC(v) (++(v))
#else
#    define WB_STAT_INC(v) ((void)0)
#endif

/* 主机侧报告种类：HID 走 wb_tx_hid，RAW 走 wb_tx_raw。 */
typedef enum { WB_HOST_HID = 0, WB_HOST_RAW } wb_host_class_t;

typedef struct {
    uint8_t class;
    uint8_t kind; /* wb_hid_t；RAW 时为 0 */
    uint8_t len;
    uint8_t data[32]; /* 最长报告为 RAW（32 字节） */
} wb_host_report_t;

static wb_host_report_t s_fifo[WB_HOST_FIFO_DEPTH];
static uint8_t s_head, s_count;
/* 状态按报告类别紧凑保存，避免每种状态都分配32字节。 */
static uint8_t s_keyboard[WB_REPORT_KBD_LEN];
static uint8_t s_nkro[WB_REPORT_NKRO_LEN];
static uint8_t s_consumer[WB_REPORT_CONSUMER_LEN];
static uint8_t s_system[WB_REPORT_SYSTEM_LEN];
static uint8_t s_fallback_order[WB_HOST_FALLBACK_COUNT], s_fallback_count;
static int32_t s_mouse_x, s_mouse_y, s_mouse_v;
static uint8_t s_mouse_buttons;

#if WB_DIAG_STATS
uint32_t wb_host_raw_rejected;
uint32_t wb_host_mouse_overflow;
#endif

static uint8_t *state_data(uint8_t kind) {
    switch (kind) {
        case WB_HID_KEYBOARD: return s_keyboard;
        case WB_HID_NKRO: return s_nkro;
        case WB_HID_CONSUMER: return s_consumer;
        case WB_HID_SYSTEM: return s_system;
        default: return NULL;
    }
}

static void fallback_mark(uint8_t kind) {
    for (uint8_t i = 0; i < s_fallback_count; ++i) {
        if (s_fallback_order[i] == kind) {
            return;
        }
    }
    s_fallback_order[s_fallback_count++] = kind;
}

static void fifo_push(uint8_t cls, uint8_t kind, const uint8_t *data, uint8_t len) {
    wb_host_report_t *entry = &s_fifo[(s_head + s_count) % WB_HOST_FIFO_DEPTH];
    entry->class = cls;
    entry->kind = kind;
    entry->len = len;
    memcpy(entry->data, data, len);
    ++s_count;
}

static int8_t mouse_chunk(int32_t value) {
    return value > 127 ? 127 : value < -127 ? -127 : (int8_t)value;
}

/* 只搬运有界数量，溢出状态排在原FIFO后，后来的报告不能越过积压。 */
static void promote_fallback(void) {
    while (s_count < WB_HOST_FIFO_DEPTH && s_fallback_count) {
        uint8_t kind = s_fallback_order[0];
        if (kind == WB_HID_MOUSE) {
            int8_t x = mouse_chunk(s_mouse_x), y = mouse_chunk(s_mouse_y), v = mouse_chunk(s_mouse_v);
            uint8_t data[WB_REPORT_MOUSE_LEN] = {s_mouse_buttons, (uint8_t)x, (uint8_t)y, (uint8_t)v};
            fifo_push(WB_HOST_HID, kind, data, sizeof(data));
            s_mouse_x -= x;
            s_mouse_y -= y;
            s_mouse_v -= v;
            if (s_mouse_x || s_mouse_y || s_mouse_v) {
                continue;
            }
        } else {
            fifo_push(WB_HOST_HID, kind, state_data(kind), wb_report_len((wb_hid_t)kind));
        }
        --s_fallback_count;
        memmove(s_fallback_order, s_fallback_order + 1, s_fallback_count);
    }
}

static bool send_report(uint8_t cls, uint8_t kind, const uint8_t *data, uint8_t len) {
    if (s_startup) { return false; }
    return (cls == WB_HOST_RAW ? wb_tx_raw(data, len)
                               : wb_tx_hid((wb_hid_t)kind, data, len)) != 0u;
}

static void submit_report(uint8_t cls, uint8_t kind, const uint8_t *data, uint8_t len) {
    promote_fallback();
    if (!s_count && send_report(cls, kind, data, len)) {
        return;
    }
    if (s_count < WB_HOST_FIFO_DEPTH) {
        fifo_push(cls, kind, data, len);
    } else if (cls == WB_HOST_RAW) {
        /* RAW不能合并或覆盖，计数仅表示主机缓存真正拒绝的新报告。 */
        WB_STAT_INC(wb_host_raw_rejected);
    } else {
        memcpy(state_data(kind), data, len);
        fallback_mark(kind);
    }
}

static void mouse_accumulate(int32_t *total, int32_t delta) {
    /* 有界内存无法保存无限位移；饱和时显式计数，避免有符号溢出。 */
    if (delta > 0 && *total > INT32_MAX - delta) {
        *total = INT32_MAX;
        WB_STAT_INC(wb_host_mouse_overflow);
    } else if (delta < 0 && *total < INT32_MIN - delta) {
        *total = INT32_MIN;
        WB_STAT_INC(wb_host_mouse_overflow);
    } else {
        *total += delta;
    }
}

void wb_host_task(void) {
    if (s_startup) { return; }
    promote_fallback();
    if (!s_count) {
        return;
    }
    wb_host_report_t *entry = &s_fifo[s_head];
    /* 每次最多一次会话排队尝试，拒绝时原样保留队首。 */
    if (send_report(entry->class, entry->kind, entry->data, entry->len)) {
        s_head = (s_head + 1u) % WB_HOST_FIFO_DEPTH;
        --s_count;
    }
}

void wb_host_clear_pending(void) {
    /* 启动期间的报告属于即将建立的新链路，不能被模式初始化清掉。 */
    if (s_startup) { return; }
    s_head = s_count = s_fallback_count = 0;
    s_mouse_x = s_mouse_y = s_mouse_v = 0;
    s_mouse_buttons = 0;
}

/* ------------------------------------------------------------------ */

static void wb_kbd(report_keyboard_t *report) {
    /* QMK共享端点可能带report_id，线上报告数据不带此前缀。 */
    uint8_t pl[WB_REPORT_KBD_LEN] = {report->mods, report->reserved};
    memcpy(&pl[2], report->keys, WB_REPORT_KBD_LEN - 2u);
    submit_report(WB_HOST_HID, WB_HID_KEYBOARD, pl, WB_REPORT_KBD_LEN);
}

static void wb_nkro(report_nkro_t *report) {
    /* 线上NKRO为修饰键+30字节位图，覆盖usage 0..239。 */
    _Static_assert(sizeof(report->bits) == WB_REPORT_NKRO_LEN - 1u, "QMK NKRO bitmap must be 30 bytes");
    uint8_t pl[WB_REPORT_NKRO_LEN];
    pl[0] = report->mods;
    memcpy(&pl[1], report->bits, WB_REPORT_NKRO_LEN - 1u);
    submit_report(WB_HOST_HID, WB_HID_NKRO, pl, WB_REPORT_NKRO_LEN);
}

static void wb_extra(report_extra_t *report) {
    uint8_t pl[2u];
    if (report->report_id == REPORT_ID_CONSUMER) {
        pl[0] = (uint8_t)(report->usage & 0xFFu);
        pl[1] = (uint8_t)(report->usage >> 8);
        submit_report(WB_HOST_HID, WB_HID_CONSUMER, pl, WB_REPORT_CONSUMER_LEN);
    } else if (report->report_id == REPORT_ID_SYSTEM) {
        pl[0] = (uint8_t)(report->usage & 0xFFu);
        submit_report(WB_HOST_HID, WB_HID_SYSTEM, pl, WB_REPORT_SYSTEM_LEN);
    }
}

static void wb_mouse(report_mouse_t *report) {
    /* 线上与两无线后端统一四字节，不支持水平滚轮h。 */
    promote_fallback();
    int32_t x = report->x, y = report->y, v = report->v;
    if (s_count >= WB_HOST_FIFO_DEPTH || s_fallback_count ||
        x < -127 || x > 127 || y < -127 || y > 127 || v < -127 || v > 127) {
        s_mouse_buttons = report->buttons;
        mouse_accumulate(&s_mouse_x, x);
        mouse_accumulate(&s_mouse_y, y);
        mouse_accumulate(&s_mouse_v, v);
        fallback_mark(WB_HID_MOUSE);
        return;
    }
    uint8_t pl[WB_REPORT_MOUSE_LEN];
    pl[0] = report->buttons;
    pl[1] = (uint8_t)(report->x & 0xFFu);
    pl[2] = (uint8_t)(report->y & 0xFFu);
    pl[3] = (uint8_t)(report->v & 0xFFu);
    submit_report(WB_HOST_HID, WB_HID_MOUSE, pl, WB_REPORT_MOUSE_LEN);
}

static uint8_t wb_leds(void) {
    return wb_led();
}

#ifdef RAW_ENABLE
static void wb_raw(uint8_t *data, uint8_t len) {
    /* 两无线链路均严格32字节且无前缀，拒绝的新RAW可由计数观察。 */
    if (!data || len != 32u) {
        WB_STAT_INC(wb_host_raw_rejected);
        return;
    }
    submit_report(WB_HOST_RAW, 0u, data, len);
}
#endif

/* 驱动表只读，放 Flash 省 24 B RAM；QMK host 层只保存指针并调用其中的回调。 */
static const host_driver_t s_wb_driver = {
    .keyboard_leds = wb_leds,
    .send_keyboard = wb_kbd,
    .send_nkro     = wb_nkro,
    .send_mouse    = wb_mouse,
    .send_extra    = wb_extra,
#ifdef RAW_ENABLE
    .send_raw_hid  = wb_raw,
#endif
};

#ifdef RAW_ENABLE
void wb_host_raw_receive(uint8_t *data, uint8_t len) {
    host_driver_t *driver = host_get_driver();
    host_set_driver((host_driver_t *)&s_wb_driver);
    raw_hid_receive(data, len);
    host_set_driver(driver);
}
#endif

/* ------------------------------------------------------------------ */

void wb_host_begin_startup(void) {
    wb_host_use_wireless(true);
    wb_host_clear_pending();
    s_startup = true;
}

void wb_host_end_startup(void) {
    s_startup = false;
}

bool wb_host_starting(void) {
    return s_startup;
}

void wb_host_use_wireless(bool on) {
    if (!on) { s_startup = false; }
    if (s_wireless == on) {
        return;
    }
    wb_host_clear_pending();
    if (on) {
        /* 保存有线驱动及NKRO标志，安装无线驱动。 */
        s_saved_driver = host_get_driver();
        s_saved_nkro   = keymap_config.nkro;
        s_wireless = true;
        host_set_driver((host_driver_t *)&s_wb_driver);
    } else {
        s_wireless = false;
        /* 恢复有线驱动及其NKRO偏好。 */
        host_set_driver(s_saved_driver);
        keymap_config.nkro = s_saved_nkro;
    }
    clear_keyboard();
}

bool wb_host_is_wireless(void) {
    return s_wireless;
}
