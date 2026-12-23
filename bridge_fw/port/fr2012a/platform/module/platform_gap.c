/**
  ******************************************************************************
  * @file    platform_gap.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   GAP SDK 适配层。
  *          把固定签名的 SDK 回调事件翻译成 link_gap_event_t，
  *          转发给基于 ctx 的链路控制器，并维护服务就绪标志与诊断计数。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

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

/**
  * @fn      platform_services_ready
  * @brief   查询 GATT 服务是否已全部注册完成。
  * @param   None
  * @retval  true 表示已收到 GAP_EVT_ALL_SVC_ADDED，可以安全广播
  */
bool platform_services_ready(void)
{
    return s_services_ready;
}

/**
  * @fn      platform_get_context
  * @brief   取得适配层绑定的系统上下文。
  * @param   None
  * @retval  绑定的上下文指针；未绑定时为 NULL
  */
system_context_t *platform_get_context(void)
{
    return s_context;
}

/**
  * @fn      platform_adapter_bind
  * @brief   绑定系统上下文，使 SDK 回调能转发到对应链路控制器。
  * @param   ctx: 系统上下文指针
  * @retval  None
  */
void platform_adapter_bind(system_context_t *ctx)
{
    s_context = ctx;
}

/**
  * @fn      forward_addr
  * @brief   组装带对端地址信息的 GAP 事件并转发给链路控制器。
  * @param   ctx: 系统上下文，未初始化时直接丢弃事件
  * @param   id: 链路层事件编号
  * @param   conidx: 链路索引
  * @param   peer_address: 对端地址（可为 NULL）
  * @param   peer_addr_type: 对端地址类型
  * @retval  None
  */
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

/**
  * @fn      forward
  * @brief   转发不带地址信息的 GAP 事件（地址类型固定为 0）。
  * @param   ctx: 系统上下文
  * @param   id: 链路层事件编号
  * @param   conidx: 链路索引
  * @param   peer_address: 对端地址（可为 NULL）
  * @retval  None
  */
static void forward(system_context_t *ctx, link_gap_event_id_t id,
                    uint8_t conidx, const uint8_t *peer_address)
{
    forward_addr(ctx, id, conidx, peer_address, 0u);
}

/* 断链/参数拒绝要把 SDK 的 reason/status 带上去，否则上层拿不到断链原因。 */
/**
  * @fn      forward_code
  * @brief   转发带原因码的 GAP 事件（断链、参数更新被拒）。
  * @param   ctx: 系统上下文，未初始化时直接丢弃事件
  * @param   id: 链路层事件编号
  * @param   conidx: 链路索引
  * @param   reason: SDK 给出的原因／状态码
  * @retval  None
  */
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

/**
  * @fn      gap_event_adapter
  * @brief   SDK 的 GAP 事件总入口：把协议栈事件翻译成链路层事件后转发。
  * @param   event: SDK 上报的 GAP 事件
  * @retval  None
  * @note    只做事件翻译与转发，不做任何策略决策（策略在 link_controller 里）；
  *          收到 GAP_EVT_ALL_SVC_ADDED 时抬升服务就绪标志并补发一次广播。
  */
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

    case GAP_SEC_EVT_MASTER_AUTH_REQ:
    case GAP_SEC_EVT_BOND_START:
        /*
         * 应用接管配对应答（见 ble_init 里的 gap_user_pairing_rsp_enable）：
         * 接受配对，但既不申请也不分发身份／签名密钥，只保留 bond_auth
         * 控制的加密密钥。这样三个通道不会把同一份本地 IRK 发给主机，
         * 主机才不会以「IRK 已被其他已配对设备使用」拒绝第二个通道。
         * 注意 conidx 必须取事件参数里的那一份：协议栈没有填顶层 conidx。
         */
        gap_pairing_rsp_v2((event->type == GAP_SEC_EVT_BOND_START)
                               ? event->param.bond_start_conidx
                               : event->param.auth_req.conidx,
                           true,
                           (uint8_t)GAP_SEC_KEY_KDIST_NONE,
                           (uint8_t)GAP_SEC_KEY_KDIST_NONE);
        break;

    default:
        break;
    }
}

/**
  * @fn      platform_adapter_init
  * @brief   向协议栈注册 GAP 事件回调。
  * @param   None
  * @retval  None
  */
void platform_adapter_init(void)
{
    gap_set_cb_func(gap_event_adapter);
}
