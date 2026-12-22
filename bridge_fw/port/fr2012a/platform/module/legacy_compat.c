#include "platform_compat.h"
#include "platform_context.h"
#include "link_controller.h"
#include "uart_context.h"
#include "hid_service.h"
#include "variable.h"
#include "user_task.h"
#include "os_task.h"
#include "os_msg_q.h"

#include <string.h>

/*
 * 为面向 SDK 的那一层（usb_dev.c、hid_service.c、
 * simple_gatt_service.c）做的兼容桥。
 * 这些文件属于 SDK／profile 层，仍然往一个 task id 投递若干事件、
 * 并且引用着旧版全局变量。桥接层持有那部分存储，
 * 把其中有产品含义的值转进 ctx 世界。
 * 无线策略本身绝不从这里驱动：
 * 链路控制器只由 link_controller 里的 GAP 事件驱动。
 */

SystemState_t g_sys;
volatile U8 Connect_Status;

/* usb_dev.c 把 USB_IN/OUT 投到这里，桥接任务再转进 ctx。 */
uint16_t user_task_id;
static U8 s_last_led_status = 0xFFu; /* 0xFF 表示强制第一次同步 */

static int compat_task_func(os_event_t *event)
{
    app_event_t app_event;
    system_context_t *ctx = platform_get_context();

    if (event == NULL || ctx == NULL) {
        return 0;
    }
    memset(&app_event, 0, sizeof(app_event));
    app_event.priority = APP_EVENT_PRIORITY_HIGH;
    switch (event->event_id) {
    case USER_EVT_USB_IN:
        app_event.id = APP_EVENT_USB_PLUG_IN;
        break;
    case USER_EVT_USB_OUT:
        app_event.id = APP_EVENT_USB_PLUG_OUT;
        break;
    default:
        return 0;
    }
    app_publish_event(ctx, &app_event);
    return 0;
}

void platform_compat_init(void)
{
    user_task_id = os_task_create(compat_task_func);
}

void platform_on_gatt_tx_complete(void)
{
    system_context_t *ctx = platform_get_context();
    if (ctx != NULL && ctx->is_initialized) {
        link_controller_on_tx_complete(&ctx->link);
    }
}

void platform_compat_poll(system_context_t *ctx)
{
    U8 led;

    if (ctx == NULL) {
        return;
    }
    hid_gatt_ccc_sync();
    led = g_sys.led_status;
    if (led == s_last_led_status) {
        return;
    }
    s_last_led_status = led;

    /* HID LED 报告（NumLock/CapsLock/…）→ 更新 ctx 并通知主控。
       低 6 位是主机 LED 状态，高 2 位保留给充电/充满标记，不能被覆盖。 */
    ctx->device.led_mask = (uint8_t)((ctx->device.led_mask & 0xC0u) |
                                      (led & 0x3Fu));
    (void)uart_link_send_hid_output(&ctx->uart_link, ctx->device.led_mask);
}
