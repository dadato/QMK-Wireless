#include "platform_context.h"

#include <string.h>

#include "gap_api.h"
#include "link_controller.h"
#include "common_types.h"

/*
 * GAP SDK 适配层 —— 固定签名的 SDK 回调进入基于 ctx 的链路控制器的
 * 唯一通道。它只做事件翻译和转发，从不做策略决策
 * （策略在 link_controller 里）。
 */

static system_context_t *s_context = NULL;
static bool s_services_ready = false;

/*
 * 诊断用：协议栈报了几次「所有服务已添加」。
 * 开机后一直是 0，说明下面那段广播重试根本没机会跑。
 */
volatile uint8_t g_gap_dbg_svc_added;
volatile uint8_t g_gap_dbg_adv_end;

bool platform_services_ready(void)
{
    return s_services_ready;
}

system_context_t *platform_get_context(void)
{
    return s_context;
}

void platform_adapter_bind(system_context_t *ctx)
{
    s_context = ctx;
}

static void forward_addr(system_context_t *ctx, link_gap_event_id_t id,
                         uint8_t conidx, const uint8_t *peer_address,
                         uint8_t peer_addr_type)
{
    link_gap_event_t event;

    if (ctx == NULL || !ctx->is_initialized) {
        return;
    }
    memset(&event, 0, sizeof(event));
    event.id = id;
    event.conidx = conidx;
    event.peer_address = peer_address;
    event.peer_addr_type = peer_addr_type;
    link_controller_on_gap_event(&ctx->link, &event);
}

static void forward(system_context_t *ctx, link_gap_event_id_t id,
                    uint8_t conidx, const uint8_t *peer_address)
{
    forward_addr(ctx, id, conidx, peer_address, 0u);
}

/* 断链/参数拒绝要把 SDK 的 reason/status 带上去，否则上层拿不到断链原因。 */
static void forward_code(system_context_t *ctx, link_gap_event_id_t id,
                         uint8_t conidx, uint8_t reason)
{
    link_gap_event_t event;

    if (ctx == NULL || !ctx->is_initialized) {
        return;
    }
    memset(&event, 0, sizeof(event));
    event.id = id;
    event.conidx = conidx;
    event.reason = reason;
    link_controller_on_gap_event(&ctx->link, &event);
}

static void gap_event_adapter(gap_event_t *event)
{
    system_context_t *ctx = s_context;

    if (event == NULL || ctx == NULL) {
        return;
    }
    switch (event->type) {
    case GAP_EVT_ADV_END:
        g_gap_dbg_adv_end++;
        forward(ctx, LINK_GAP_EVT_ADVERTISING_END, 0u, NULL);
        break;

    case GAP_EVT_ALL_SVC_ADDED:
        /*
         * 两种原始模式都是在 GATT 就绪之后才开始广播。
         * 这也是 gap_start_advertising() 唯一会被真正执行的时刻，
         * 所以先把就绪标志抬起来：
         * link_controller_start() 里更早的那次调用预期是被拒绝的。
         */
        s_services_ready = true;
        g_gap_dbg_svc_added++;
        (void)link_controller_start_advertising(&ctx->link);
        break;

    case GAP_EVT_SLAVE_CONNECT:
        forward_addr(ctx, LINK_GAP_EVT_CONNECTED,
                     event->param.slave_connect.conidx,
                     event->param.slave_connect.peer_addr.addr,
                     event->param.slave_connect.addr_type);
        break;

    case GAP_SEC_EVT_SLAVE_ENCRYPT:
        forward(ctx, LINK_GAP_EVT_ENCRYPTED,
                event->param.slave_encrypt_conidx, NULL);
        break;

    case GAP_EVT_MTU:
        forward(ctx, LINK_GAP_EVT_MTU_UPDATED,
                event->param.mtu.conidx, NULL);
        break;

    case GAP_EVT_DISCONNECT:
        forward_code(ctx, LINK_GAP_EVT_DISCONNECTED,
                     event->param.disconnect.conidx,
                     event->param.disconnect.reason);
        break;

    case GAP_EVT_LINK_PARAM_UPDATE:
        forward(ctx, LINK_GAP_EVT_PARAM_UPDATED,
                event->param.link_update.conidx, NULL);
        break;

    case GAP_EVT_LINK_PARAM_REJECT:
        forward_code(ctx, LINK_GAP_EVT_PARAM_REJECTED,
                     event->param.link_reject.conidx,
                     event->param.link_reject.status);
        break;

    default:
        break;
    }
}

void platform_adapter_init(void)
{
    gap_set_cb_func(gap_event_adapter);
}
