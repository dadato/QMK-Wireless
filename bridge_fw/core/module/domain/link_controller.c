/**
  ******************************************************************************
  * @file    link_controller.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   无线链路控制器实现：统一管理 BLE 与 Dongle 两种模式下的广播、回连、
  *          连接状态机、HID 报告排队收发、电量上报、USB 配置同步及射频测试。
  *          所有硬件/协议栈调用均经由注入的后端接口，不直接触碰 SDK。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组领域层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include "link_controller.h"

#include <string.h>

#include "bond_store.h"
#include "common_types.h"
#include "v2_debug.h"
#include "platform_context.h"
#include "uart_context.h"

/*
 * Link controller - owns all wireless behaviour.
 * Every rule here mirrors docs/02_无线连接行为快照.md.  The SDK is never
 * touched directly: all hardware/stack calls go through the injected backends.
 */

#define LINK_BLE_ADDRESS_BYTE2_BASE 0x10u   /* unique_id[2] + 1：配对时本地地址必须换一个 */
#define LINK_BLE_ADDRESS_BYTE3_BASE 0x11u
#define LINK_BLE_ADDRESS_BYTE4_BASE 0x10u
#define LINK_BLE_ADDRESS_BYTE5_BASE 0xC0u
#define LINK_CONN_PARAM_UPDATE_DELAY_MS 3000u
#define LINK_SAVE_MAX_RETRIES 3u
#define LINK_CONN_INTERVAL 6u
#define LINK_CONN_LATENCY  0u
#define LINK_CONN_TIMEOUT  300u

/*
 * 回连广播加固的三个时间常数：
 *   SETTLE   —— 深睡刚退出时 RTC／事件调度才恢复，先让协议栈跑几毫秒再开广播；
 *   DIRECT   —— 定向广播只发给已绑定的那台主机，若它当时没在扫就没人应答，
 *               这个窗口过后换成带名称的普通广播，任何扫描端都能看到；
 *   RETRY    —— 广播请求被后端拒绝或意外停下时的兜底重试间隔。
 */
#define LINK_ADV_SETTLE_MS        120u
#define LINK_ADV_DIRECT_WINDOW_MS 1500u
#define LINK_ADV_RETRY_MS         500u
    /*
     * 软复位预告期：模式切换受理后先「挂牌」这段时间，
     * 期间除 RESET 外的命令一律回 LINK_UNAVAILABLE，
     * 主控才有机会看到「正在重启」而不是把命令发进复位黑窗里丢掉。
     */
#define LINK_RESET_NOTICE_MS      300u

static void pending_flush(link_context_t *ctx);
static void battery_report_flush(link_context_t *ctx);
static void usb_sync_arm(link_context_t *ctx);
static void usb_sync_cancel(link_context_t *ctx);

/*
 * 上电调试量，由调试器直接从 RAM 读出来
 * （refactor/tools/jlink/rf_jlink_state.py），不走串口。
 * 它们回答的正是这套固件最难问出口的两个问题：
 * 「到底是哪条命令到了」和「新模式／通道存进去了没有」。
 */
volatile uint8_t g_link_dbg_cmd_id;        /* 最近收到的 V2 命令号 */
volatile uint8_t g_link_dbg_cmd_param;     /* 它的第一个参数 */
volatile uint8_t g_link_dbg_save_result;   /* 0 = 未尝试，1 = 成功，2 = 失败 */
volatile uint8_t g_link_dbg_save_channel;  /* 交给 bond_store 的通道值 */
volatile uint8_t g_link_dbg_adv_ok;        /* 后端接受的广播请求数 */
volatile uint8_t g_link_dbg_adv_fail;      /* 后端拒绝的广播请求数 */
volatile uint32_t g_link_pending_overflow;

/* 断链原因与被谁清的加密标志，调试器从 RAM 读出来回查。 */
volatile uint8_t g_link_dbg_disc_reason;
volatile uint8_t g_link_dbg_disc_enc;
volatile uint8_t g_link_dbg_disc_tag;

/* ------------------------------ 调试与持久化辅助 ------------------------------ */
/* 记录「谁可能去断链」，DISC 之后可回查最后一次的 tag。 */

/**
  * @fn      diag_tag
  * @brief   记录最后一次主动发起断链的操作来源标签，供 DISC 事件后从 RAM 回查定位。
  * @param   ctx: 链路上下文（本函数未使用）
  * @param   tag: 操作来源标签，1=进 USB，2=进深睡，3=SLEEP 命令，4=SET_OFFLINE，
  *              5=射频测试，6=SET_CHANNEL，7=RECONNECT，8=PAIR，
  *              9=出厂复位，10=离线时拒绝连接
  * @retval  None
  */
static void diag_tag(link_context_t *ctx, uint8_t tag)
{
    (void)ctx;
    g_link_dbg_disc_tag = tag;
}

/**
  * @fn      save_config
  * @brief   把当前工作模式、通道、连接意图及各通道地址代数写入 bond_store 持久化。
  * @param   ctx: 链路上下文，need_save_config 为 false 时直接返回
  * @retval  None
  * @note    保存失败时做有界重试（LINK_SAVE_MAX_RETRIES 次），避免无休止擦写 Flash。
  */
static void save_config(link_context_t *ctx)
{
    bond_config_t config;
    uint8_t i;

    if (ctx == NULL || !ctx->need_save_config) {
        return;
    }
    config.work_mode = (uint8_t)ctx->device->mode;
    config.ble_channel = ctx->device->channel;
    config.intent = (ctx->device->link_intent == LINK_INTENT_PAIRING)
                        ? BOND_INTENT_PAIRING : BOND_INTENT_RECONNECT;
    for (i = 0u; i < LINK_CHANNEL_COUNT; ++i) {
        config.addr_gen[i] = ctx->addr_gen[i];
    }
    g_link_dbg_save_channel = config.ble_channel;
    if (bond_store_save_config(&config)) {
        g_link_dbg_save_result = 1u;
        ctx->need_save_config = false;
        ctx->save_fail_count = 0u;
    } else {
        g_link_dbg_save_result = 2u;
        if (++ctx->save_fail_count >= LINK_SAVE_MAX_RETRIES) {
            ctx->need_save_config = false; /* 有界重试，不做无休止擦写 */
        }
    }
}

/**
  * @fn      link_controller_get_addr_gen
  * @brief   读取指定通道当前的 BLE 地址代数。
  * @param   ctx: 链路上下文
  * @param   channel: 通道号（0..LINK_CHANNEL_COUNT-1）
  * @retval  地址代数（0..BOND_STORE_ADDR_GEN_MAX），参数非法或越界时返回 0
  */
uint8_t link_controller_get_addr_gen(const link_context_t *ctx, uint8_t channel)
{
    if (ctx == NULL || channel >= LINK_CHANNEL_COUNT) {
        return 0u;
    }
    if (ctx->addr_gen[channel] > BOND_STORE_ADDR_GEN_MAX) {
        return 0u;                 /* 钳位：代数范围是 0..15 */
    }
    return ctx->addr_gen[channel];
}

/**
  * @fn      link_controller_set_addr_gen
  * @brief   设置指定通道的 BLE 地址代数，并标记配置需要落盘。
  * @param   ctx: 链路上下文
  * @param   channel: 通道号（0..LINK_CHANNEL_COUNT-1）
  * @param   generation: 新的地址代数，超出合法范围时钳位为 0
  * @retval  None
  */
void link_controller_set_addr_gen(link_context_t *ctx, uint8_t channel, uint8_t generation)
{
    if (ctx == NULL || channel >= LINK_CHANNEL_COUNT) {
        return;
    }
    ctx->addr_gen[channel] = (generation <= BOND_STORE_ADDR_GEN_MAX) ? generation : 0u;
    ctx->need_save_config = true;
}

/* ------------------------------ USB 配置与上下文初始化 ------------------------------ */

/**
  * @fn      usb_cfg_set_defaults
  * @brief   把 USB 配置（VID/PID、设备名、厂商名、自动同步开关）恢复为编译期默认值。
  * @param   ctx: 链路上下文，配置字段被直接写入
  * @retval  None
  */
static void usb_cfg_set_defaults(link_context_t *ctx)
{
    const char *name = BOND_STORE_USB_NAME_DEFAULT;
    const char *manufacturer = BOND_STORE_USB_MANUFACTURER_DEFAULT;
    uint8_t name_len = (uint8_t)strlen(name);
    uint8_t manufacturer_len = (uint8_t)strlen(manufacturer);

    if (name_len > PROTOCOL_V2_USB_NAME_MAX) {
        name_len = PROTOCOL_V2_USB_NAME_MAX;
    }
    if (manufacturer_len > PROTOCOL_V2_USB_MANUFACTURER_MAX) {
        manufacturer_len = PROTOCOL_V2_USB_MANUFACTURER_MAX;
    }
    ctx->usb_cfg_vid = BOND_STORE_USB_VID_DEFAULT;
    ctx->usb_cfg_pid = BOND_STORE_USB_PID_DEFAULT;
    memcpy(ctx->usb_cfg_name, name, name_len);
    ctx->usb_cfg_name[name_len] = '\0';
    ctx->usb_cfg_name_len = name_len;
    memcpy(ctx->usb_cfg_manufacturer, manufacturer, manufacturer_len);
    ctx->usb_cfg_manufacturer[manufacturer_len] = '\0';
    ctx->usb_cfg_manufacturer_len = manufacturer_len;
    ctx->usb_auto_sync = true;      /* 默认打开配对后自动同步 */
}

/**
  * @fn      usb_cfg_load
  * @brief   从 bond_store 载入缓存的 USB 配置，无记录时保留默认值。
  * @param   ctx: 链路上下文，配置字段被更新
  * @retval  None
  */
static void usb_cfg_load(link_context_t *ctx)
{
    uint16_t vid;
    uint16_t pid;
    char name[PROTOCOL_V2_USB_NAME_MAX + 1u];
    char manufacturer[PROTOCOL_V2_USB_MANUFACTURER_MAX + 1u];
    uint8_t name_len = 0u;
    uint8_t manufacturer_len = 0u;
    bool auto_sync = true;

    usb_cfg_set_defaults(ctx);
    if (bond_store_load_usb_config(&vid, &pid, name, &name_len,
                                   manufacturer, &manufacturer_len, &auto_sync)) {
        ctx->usb_cfg_vid = vid;
        ctx->usb_cfg_pid = pid;
        memcpy(ctx->usb_cfg_name, name, name_len);
        ctx->usb_cfg_name[name_len] = '\0';
        ctx->usb_cfg_name_len = name_len;
        memcpy(ctx->usb_cfg_manufacturer, manufacturer, manufacturer_len);
        ctx->usb_cfg_manufacturer[manufacturer_len] = '\0';
        ctx->usb_cfg_manufacturer_len = manufacturer_len;
        ctx->usb_auto_sync = auto_sync;
    }
}

/**
  * @fn      usb_cfg_persist
  * @brief   把当前的 USB 配置写入 bond_store，供接收器重新配对后自动同步。
  * @param   ctx: 链路上下文
  * @retval  true: 写入成功；false: 写入失败
  */
static bool usb_cfg_persist(link_context_t *ctx)
{
    return bond_store_save_usb_config(ctx->usb_cfg_vid, ctx->usb_cfg_pid,
                                      ctx->usb_cfg_name, ctx->usb_cfg_name_len,
                                      ctx->usb_cfg_manufacturer,
                                      ctx->usb_cfg_manufacturer_len,
                                      ctx->usb_auto_sync);
}

/**
  * @fn      link_context_init
  * @brief   清零并初始化链路上下文，绑定设备状态与 HAL/后端指针，并载入 USB 配置。
  * @param   ctx: 待初始化的链路上下文
  * @param   device: 设备状态对象指针
  * @param   hal: 硬件抽象层上下文
  * @param   ble: BLE 后端接口
  * @param   dongle: Dongle 后端接口
  * @retval  None
  */
void link_context_init(link_context_t *ctx,
                       device_state_t *device,
                       const hal_context_t *hal,
                       const link_ble_backend_t *ble,
                       const link_dongle_backend_t *dongle)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    ctx->device = device;
    ctx->hal = hal;
    ctx->ble = ble;
    ctx->dongle = dongle;
    ctx->tx_credit = LINK_TX_CREDIT_DEFAULT;
    ctx->ble_battery_report_enabled = true;
    usb_cfg_load(ctx);
}

/*
 * 启动第 1 步：从 flash 恢复模式／通道／意图。
 * 这一步必须在注册 GATT 服务之前跑，
 * 因为注册哪些服务取决于恢复出来的模式。
 * 以前放到后面加载，结果设备按持久化的模式在广播，
 * 注册的却只有默认模式那一套服务。
 */
/* ------------------------------ 启动与配置恢复 ------------------------------ */

/**
  * @fn      link_controller_load_config
  * @brief   启动第 1 步：从 Flash 恢复工作模式、通道、连接意图与地址代数，
  *          并通知 Dongle 后端加载其 bond 快照。
  * @param   ctx: 链路上下文
  * @retval  true: 配置从 Flash 成功载入；false: 使用默认配置或参数非法
  * @note    必须在注册 GATT 服务之前调用，因为注册哪些服务取决于恢复出的模式。
  */
bool link_controller_load_config(link_context_t *ctx)
{
    bond_config_t config;
    bool loaded;

    if (ctx == NULL || ctx->device == NULL || ctx->hal == NULL) {
        return false;
    }

    loaded = bond_store_load_config(&config);
    if (loaded) {
        ctx->device->mode = (config.work_mode <= DEVICE_MODE_USB)
                                ? (device_mode_t)config.work_mode : DEVICE_MODE_BLE;
        ctx->device->channel = (config.ble_channel < LINK_CHANNEL_COUNT)
                                   ? config.ble_channel : 0u;
        ctx->device->link_intent = (config.intent == BOND_INTENT_PAIRING)
                                       ? LINK_INTENT_PAIRING : LINK_INTENT_RECONNECT;
        ctx->addr_gen[0] = config.addr_gen[0];
        ctx->addr_gen[1] = config.addr_gen[1];
        ctx->addr_gen[2] = config.addr_gen[2];
    } else {
        ctx->device->mode = DEVICE_MODE_BLE;
        ctx->device->channel = 0u;
        ctx->device->link_intent = LINK_INTENT_RECONNECT;
        ctx->need_save_config = true;
    }
        /*
     * Dongle 后端自己保存一份 bond 快照。
     * 要在第一次定向广播之前加载它，
     * 否则每次重启都对着 00:00:... 去连。
     */
    if (ctx->dongle != NULL && ctx->dongle->load_bond_info != NULL) {
        uint8_t peer_address[6];
        bool is_bonded = false;
        (void)ctx->dongle->load_bond_info(peer_address, &is_bonded);
    }
    ctx->device->link_state = LINK_STATE_IDLE;
    ctx->is_initialized = true;
    RF_V2_DBG_I("[RF][LINK] config %s: mode=%d channel=%d intent=%d bond[0..2]=%d/%d/%d\r\n",
                loaded ? "loaded" : "default",
                (int)ctx->device->mode, (int)ctx->device->channel,
                (int)ctx->device->link_intent,
                (int)ctx->addr_gen[0], (int)ctx->addr_gen[1],
                (int)ctx->addr_gen[2]);
    return loaded;
}

/* 启动第 2 步：打开第一个广播窗口。 */
/**
  * @fn      link_controller_start
  * @brief   启动第 2 步：在上下文已初始化后打开第一个广播窗口。
  * @param   ctx: 链路上下文
  * @retval  true: 广播已成功启动；false: 上下文无效或后端拒绝
  */
bool link_controller_start(link_context_t *ctx)
{
    if (ctx == NULL || !ctx->is_initialized) {
        return false;
    }
    return link_controller_start_advertising(ctx);
}

/*
 * 按给定的地址代数，为某个通道构造对外的 BLE 地址。
 * byte3 标识通道、byte4 标识代数，
 * 所以两个通道永不冲突，而换一代就是一个主控从未见过的 MAC。
 */
/* ------------------------------ BLE 地址构造 ------------------------------ */

/**
  * @fn      build_ble_address
  * @brief   依据芯片唯一 ID、通道号和地址代数构造 6 字节 BLE 对外地址。
  * @param   ctx: 链路上下文（用于读取系统唯一 ID）
  * @param   channel: 通道号，写入地址 byte3 以区分通道
  * @param   generation: 地址代数，写入地址 byte4 以区分配对代次
  * @param   out_address: 输出缓冲区，长度 6 字节
  * @retval  None
  */
static void build_ble_address(const link_context_t *ctx, uint8_t channel,
                              uint8_t generation, uint8_t out_address[6])
{
    uint8_t unique_id[6];

    ctx->hal->system->get_unique_id(unique_id);
    out_address[0] = unique_id[0];
    out_address[1] = unique_id[1];
    out_address[2] = (uint8_t)(unique_id[2] + 1u);
    out_address[3] = (uint8_t)(LINK_BLE_ADDRESS_BYTE3_BASE + channel);
    out_address[4] = (uint8_t)(LINK_BLE_ADDRESS_BYTE4_BASE + generation);
    out_address[5] = LINK_BLE_ADDRESS_BYTE5_BASE;
}

/**
  * @fn      link_controller_derive_ble_address
  * @brief   为当前通道和连接意图推导对外 BLE 地址（配对时用代数 +1，回连时用当前代数）。
  * @param   ctx: 链路上下文
  * @param   out_address: 输出缓冲区，长度 6 字节
  * @retval  None
  */
void link_controller_derive_ble_address(link_context_t *ctx, uint8_t out_address[6])
{
    uint8_t channel;
    uint8_t generation;

    if (ctx == NULL || out_address == NULL || ctx->hal == NULL ||
        ctx->hal->system == NULL || ctx->hal->system->get_unique_id == NULL) {
        return;
    }
    channel = (ctx->device->channel < LINK_CHANNEL_COUNT) ? ctx->device->channel : 0u;
    generation = link_controller_get_addr_gen(ctx, channel);

        /*
     * 配对和回连刻意用不同的地址，与原版固件完全一致
     * （f_BLE_Pair 用 0x10 + idx_tab + 1，回连用 0x10 + idx_tab）：
     *   - 配对  ：代数 + 1 → 主控从未绑定过的 MAC，
     *                        于是「再配一次」总是从全新配对开始，
     *                        不会卡在一个过期的密钥上；
     *   - 回连  ：代数     → 上次配对时用的那个 MAC，
     *                        也正是主控记录在案的那一个。
     * 配对成功之后会把代数推进（见 LINK_GAP_EVT_ENCRYPTED），
     * 刚刚配上的地址从那时起就成为回连用的地址。
     */
    if (ctx->device->link_intent == LINK_INTENT_PAIRING) {
        generation = (uint8_t)((generation + 1u) % BOND_STORE_ADDR_GEN_COUNT);
    }
    build_ble_address(ctx, channel, generation, out_address);
}

/* ------------------------------ 广播与连接控制 ------------------------------ */

/**
  * @fn      link_controller_start_advertising
  * @brief   按当前模式与连接意图启动广播（BLE 或 Dongle），成功后置为 ADVERTISING 状态。
  * @param   ctx: 链路上下文
  * @retval  true: 后端已接受广播请求；false: 状态不允许或后端拒绝
  * @note    仅在后端真正接受请求后才更新 link_state，避免虚假的广播状态。
  */
bool link_controller_start_advertising(link_context_t *ctx)
{
    bool is_pairing;
    bool is_directed;

    if (ctx == NULL || !ctx->is_initialized || ctx->device->mode == DEVICE_MODE_USB ||
        ctx->device->is_offline || ctx->device->link_state == LINK_STATE_OFFLINE ||
        ctx->rf_test_active || ctx->rf_test_reset_pending) {
        return false;
    }
    is_pairing = (ctx->device->link_intent == LINK_INTENT_PAIRING);
    is_directed = !is_pairing && !ctx->adv_undirect;
    RF_V2_DBG_I("[RF][LINK] start adv mode=%d channel=%d pairing=%d direct=%d state=%d\r\n",
                (int)ctx->device->mode, (int)ctx->device->channel,
                (int)is_pairing, (int)is_directed, (int)ctx->device->link_state);

    if (ctx->device->mode == DEVICE_MODE_BLE) {
        uint8_t mac[6];
        if (ctx->ble == NULL || ctx->ble->set_running_address == NULL ||
            ctx->ble->start_advertising == NULL) {
            return false;
        }
        link_controller_derive_ble_address(ctx, mac);
        if (!ctx->ble->set_running_address(mac)) {
            return false;
        }
                /*
         * 只有后端真的接受了请求，才宣称自己处于 ADVERTISING。
         * 原来先设状态，结果一次被拒的调用看起来像广播成功，
         * 主控侧测到的 link_state 是 ADVERTISING，空中却什么都没有。
         */
        if (!ctx->ble->start_advertising(is_directed, is_pairing, 0u)) {
            g_link_dbg_adv_fail++;
            RF_V2_DBG_W("[RF][LINK] adv refused mode=%d channel=%d pairing=%d\r\n",
                        (int)ctx->device->mode, (int)ctx->device->channel,
                        (int)is_pairing);
            return false;
        }
        g_link_dbg_adv_ok++;
        ctx->device->link_state = LINK_STATE_ADVERTISING;
                /*
         * 定向广播窗口从这一刻开始算：窗口内主控若正好在扫就秒连，
         * 扫不到则由 adv_supervisor() 换成普通广播，不再干等主控重试。
         */
        if (ctx->hal != NULL && ctx->hal->system != NULL &&
            ctx->hal->system->get_tick_ms != NULL) {
            ctx->adv_undirect_at_ms = is_directed
                                          ? (ctx->hal->system->get_tick_ms() +
                                             LINK_ADV_DIRECT_WINDOW_MS)
                                          : 0u;
        }
        return true;
    }

    if (ctx->device->mode == DEVICE_MODE_DONGLE) {
        if (ctx->dongle == NULL || ctx->dongle->start_advertising == NULL) {
            return false;
        }
                /*
         * D-03/D-04/D-05：任何非配对意图都走 HDC_DIRECT
         * （包括断链之后的 intent NONE），配对走 UNDIRECT；时长 100。
         */
        if (!ctx->dongle->start_advertising(!is_pairing, is_pairing, 100u)) {
            g_link_dbg_adv_fail++;
            return false;
        }
        g_link_dbg_adv_ok++;
        ctx->device->link_state = LINK_STATE_ADVERTISING;
        return true;
    }
    return false;
}

/**
  * @fn      link_controller_stop_advertising
  * @brief   停止当前模式的广播并清理广播加固状态（延迟、定向窗口及重试标记）。
  * @param   ctx: 链路上下文
  * @retval  true: 后端已停止广播；false: 未处于可停广播的模式或后端失败
  */
bool link_controller_stop_advertising(link_context_t *ctx)
{
    if (ctx == NULL) {
        return false;
    }
    /* 主动停广播（配对、换通道、切模式）时把加固状态清干净，
     * 让下一次仍然从「定向广播」开始计时。 */
    ctx->adv_start_pending = false;
    ctx->adv_undirect = false;
    ctx->adv_undirect_at_ms = 0u;
    if (ctx->device->link_state == LINK_STATE_ADVERTISING) {
        ctx->device->link_state = LINK_STATE_IDLE;
    }
    if (ctx->device->mode == DEVICE_MODE_BLE && ctx->ble != NULL &&
        ctx->ble->stop_advertising != NULL) {
        return ctx->ble->stop_advertising();
    }
    if (ctx->device->mode == DEVICE_MODE_DONGLE && ctx->dongle != NULL &&
        ctx->dongle->stop_advertising != NULL) {
        return ctx->dongle->stop_advertising();
    }
    return false;
}

/**
  * @fn      link_controller_disconnect
  * @brief   断开当前已连接的活动链路（按 BLE/Dongle 模式分派到对应后端）。
  * @param   ctx: 链路上下文
  * @retval  true: 断链请求已发出；false: 当前未连接或后端不可用
  */
bool link_controller_disconnect(link_context_t *ctx)
{
    if (ctx == NULL || ctx->device->link_state != LINK_STATE_CONNECTED) {
        return false;
    }
    if (ctx->device->mode == DEVICE_MODE_BLE && ctx->ble != NULL &&
        ctx->ble->disconnect != NULL) {
        return ctx->ble->disconnect(ctx->active_conidx);
    }
    if (ctx->device->mode == DEVICE_MODE_DONGLE && ctx->dongle != NULL &&
        ctx->dongle->disconnect != NULL) {
        return ctx->dongle->disconnect(ctx->active_conidx);
    }
    return false;
}

/**
  * @fn      link_controller_enter_usb_mode
  * @brief   切换到 USB 模式：释放全部按键、断开并停止广播，将链路置为 OFFLINE。
  * @param   ctx: 链路上下文
  * @retval  true: 切换完成；false: ctx 为空
  */
bool link_controller_enter_usb_mode(link_context_t *ctx)
{
    if (ctx == NULL) {
        return false;
    }
    diag_tag(ctx, 1u);
    (void)link_controller_release_all_reports(ctx);
    (void)link_controller_disconnect(ctx);
    (void)link_controller_stop_advertising(ctx);
    ctx->device->mode = DEVICE_MODE_USB;
    ctx->device->link_state = LINK_STATE_OFFLINE;
    ctx->is_link_encrypted = false;
    return true;
}

/* 进入深度睡眠前停掉射频活动，避免协议栈在休眠期间仍有待处理事件。 */
/**
  * @fn      link_controller_enter_deep_sleep
  * @brief   进入深度睡眠前停止全部射频活动：置离线标志、释放按键、断链并停广播。
  * @param   ctx: 链路上下文
  * @retval  true: 已进入离线；false: 参数非法或当前为 USB 模式
  * @note    必须先置 is_offline 再断链，防止异步 GAP 回调重启广播导致深睡失败。
  */
bool link_controller_enter_deep_sleep(link_context_t *ctx)
{
    if (ctx == NULL || ctx->device == NULL || ctx->device->mode == DEVICE_MODE_USB) {
        return false;
    }
    diag_tag(ctx, 2u);
    /* 先置离线再断链：GAP 断链事件是异步/同步回调的，
     * is_offline 必须已经在位，否则回调会立刻重启广播并导致深睡条件失败。 */
    ctx->device->is_offline = true;
    (void)link_controller_release_all_reports(ctx);
    (void)link_controller_disconnect(ctx);
    (void)link_controller_stop_advertising(ctx);
    ctx->device->link_state = LINK_STATE_OFFLINE;
    ctx->is_link_encrypted = false;
    ctx->adv_start_pending = false;
    ctx->adv_undirect = false;
    ctx->adv_undirect_at_ms = 0u;
    return true;
}

/* 主控唤醒后恢复离线前状态：重新广播/回连已绑定主机。 */
/**
  * @fn      link_controller_wake_from_deep_sleep
  * @brief   主控唤醒后恢复离线前状态：清除离线标志，延迟一小段时间后重新广播/回连。
  * @param   ctx: 链路上下文
  * @retval  true: 已恢复；false: 参数非法或当前为 USB 模式
  * @note    不在此刻立刻开广播，而是交给广播监督器在 LINK_ADV_SETTLE_MS 后启动。
  */
bool link_controller_wake_from_deep_sleep(link_context_t *ctx)
{
    if (ctx == NULL || ctx->device == NULL || ctx->device->mode == DEVICE_MODE_USB) {
        return false;
    }
    ctx->device->is_offline = false;
    if (ctx->device->link_state == LINK_STATE_OFFLINE) {
        ctx->device->link_state = LINK_STATE_IDLE;
    }
    ctx->device->link_intent = LINK_INTENT_RECONNECT;
    ctx->adv_undirect = false;
        /*
     * 不在这一刻直接开广播：深睡退出时 RTC 和协议栈事件调度刚刚恢复，
     * 立刻下发广播参数容易让主控的第一次连接「连上就掉」，
     * 表现就是唤醒后首次回连失败、要等主机自己重试一次才稳。
     * 交给 link_controller_tick() 里的广播监督器延迟 LINK_ADV_SETTLE_MS 再开，
     * 并且定向窗口过后自动退回普通广播。
     */
    ctx->adv_start_pending = true;
    ctx->adv_start_at_ms = (ctx->hal != NULL && ctx->hal->system != NULL &&
                            ctx->hal->system->get_tick_ms != NULL)
                               ? (ctx->hal->system->get_tick_ms() + LINK_ADV_SETTLE_MS)
                               : 0u;
    ctx->adv_undirect_at_ms = 0u;
    ctx->last_adv_retry_ms = ctx->adv_start_at_ms;
    return true;
}

/* ------------------------------ GAP 事件处理 ------------------------------ */

/**
  * @fn      link_controller_on_gap_event
  * @brief   处理协议栈上报的 GAP 事件（广播结束、连接、加密、MTU、断链、参数更新），
  *          驱动连接状态机并触发报告/电量上报刷新。
  * @param   ctx: 链路上下文
  * @param   event: GAP 事件描述结构
  * @retval  None
  * @note    射频测试期间直接忽略所有 GAP 事件，避免干扰测试流程。
  */
void link_controller_on_gap_event(link_context_t *ctx, const link_gap_event_t *event)
{
    if (ctx != NULL && (ctx->rf_test_active || ctx->rf_test_reset_pending)) {
        return;
    }
    if (ctx == NULL || event == NULL) {
        return;
    }
    RF_V2_DBG_I("[RF][LINK] gap event=%d conidx=%d mode=%d state=%d encrypted=%d\r\n",
                (int)event->id, (int)event->conidx, (int)ctx->device->mode,
                (int)ctx->device->link_state, (int)ctx->is_link_encrypted);
    switch (event->id) {
    case LINK_GAP_EVT_ADVERTISING_END:                /*
         * 连接建立时协议栈也会报 ADV_END（广播被连接终止）。
         * 已连接时不能重启广播，否则会把 CONNECTED 覆盖回 ADVERTISING。
         */
        if (ctx->device->link_state == LINK_STATE_CONNECTED) {
            break;
        }
                /*
         * B-06/D-05：保持广播。
         * Dongle 即使 intent 为 NONE 也要继续广播。
         */
        if (!ctx->device->is_offline && ctx->device->mode != DEVICE_MODE_USB &&
            !(ctx->device->mode == DEVICE_MODE_BLE &&
              ctx->device->link_intent == LINK_INTENT_NONE)) {
            (void)link_controller_start_advertising(ctx);
        }
        break;

    case LINK_GAP_EVT_CONNECTED:
        if (ctx->device->is_offline) {
            if (ctx->device->mode == DEVICE_MODE_BLE && ctx->ble != NULL &&
                ctx->ble->disconnect != NULL) {
                diag_tag(ctx, 10u);
                (void)ctx->ble->disconnect(event->conidx);
            }
            break;
        }
        ctx->device->link_state = LINK_STATE_CONNECTED;
        ctx->active_conidx = event->conidx;
        ctx->tx_credit = LINK_TX_CREDIT_DEFAULT;
        ctx->is_link_encrypted = false;
        /* 连上了：下次断链重新从「定向广播」开始计时。 */
        ctx->adv_start_pending = false;
        ctx->adv_undirect = false;
        ctx->adv_undirect_at_ms = 0u;
        if (ctx->device->mode == DEVICE_MODE_BLE && ctx->ble != NULL) {
            if (event->peer_address != NULL && ctx->ble->save_peer != NULL) {
                (void)ctx->ble->save_peer(event->peer_address, event->peer_addr_type);
            }
            /* B-07：BLE 关掉 latency 并请求 MTU。 */
            if (ctx->ble->set_latency_enabled != NULL) {
                (void)ctx->ble->set_latency_enabled(event->conidx, false);
            }
            if (ctx->ble->request_mtu_exchange != NULL) {
                (void)ctx->ble->request_mtu_exchange(event->conidx);
            }
        } else if (ctx->device->mode == DEVICE_MODE_DONGLE) {
                        /*
             * D-06：取消定向广播重试定时器、保存 bond、清意图。
             * Dongle 不请求 MTU（与 BLE 路径不同）。
             */
            if (ctx->dongle != NULL && ctx->dongle->on_connected != NULL) {
                (void)ctx->dongle->on_connected();
            }
            ctx->device->link_intent = LINK_INTENT_NONE;
            if (ctx->dongle != NULL && ctx->dongle->store_bond_info != NULL &&
                event->peer_address != NULL) {
                (void)ctx->dongle->store_bond_info(event->peer_address);
            }
            ctx->usb_sync_done = false;
            usb_sync_arm(ctx);
            pending_flush(ctx);
        }
        battery_report_flush(ctx);
        break;

    case LINK_GAP_EVT_ENCRYPTED:
        ctx->device->link_state = LINK_STATE_CONNECTED;
        ctx->is_link_encrypted = true;
        if (ctx->device->mode == DEVICE_MODE_BLE) {
                        /*
             * 刚刚完成一次配对，所以把这个通道的地址代数推进一位：
             * 我们配对时用的地址（0x10 + gen + 1）
             * 从此变成回连用的地址（0x10 + gen'）。
             * 没有这一步，下一次回连广播的还是老地址，
             * 而那个地址恰好是主控已经不再持有密钥的那一个。
             * 不调用 SDK gap_bond_manager_get_info_local 清理退休地址上的旧 bond：
             * 清绑定后本地绑定区为空，该调用会触发 user_bond_manage.c 502
             * 断言并看门狗重启，导致新配对在加密完成时中断。
             */
            if (ctx->device->link_intent == LINK_INTENT_PAIRING) {
                uint8_t generation = link_controller_get_addr_gen(ctx, ctx->device->channel);

                link_controller_set_addr_gen(ctx, ctx->device->channel,
                                             (uint8_t)((generation + 1u) %
                                                       BOND_STORE_ADDR_GEN_COUNT));
                RF_V2_DBG_I("[RF][LINK] paired ch=%d addr_gen %d->%d\r\n",
                            (int)ctx->device->channel, (int)generation,
                            (int)link_controller_get_addr_gen(ctx, ctx->device->channel));
            }
            ctx->device->link_intent = LINK_INTENT_NONE;
            if (ctx->ble != NULL && ctx->ble->set_latency_enabled != NULL) {
                /* VIA / HID 请求-应答需要每个连接事件都能收发，不能重新打开 latency。 */
                (void)ctx->ble->set_latency_enabled(ctx->active_conidx, false);
            }
            ctx->conn_param_update_at_ms = 1u; /* 下一个 tick 里调度 */
            /* 加密完成 → 链路可用，把排队的报告冲出去。 */
            pending_flush(ctx);
        } else if (ctx->device->mode == DEVICE_MODE_DONGLE) {
            /* 若连接事件早于接收器就绪，这里补一次；已同步过则不会重复。 */
            usb_sync_arm(ctx);
        }
        battery_report_flush(ctx);
        break;

    case LINK_GAP_EVT_MTU_UPDATED:
                /*
         * D-07：不做任何策略动作。
         * 原来在这里清 link_intent，会把配对意图在 LINK_GAP_EVT_ENCRYPTED
         * 之前就抹掉，于是跳过删除过期 bond 这一步。
         * 配对意图只在 ENCRYPTED／CONNECTED 时清。
         */
        break;

    case LINK_GAP_EVT_DISCONNECTED:
        g_link_dbg_disc_reason = event->reason;
        g_link_dbg_disc_enc = ctx->is_link_encrypted ? 1u : 0u;
        ctx->is_link_encrypted = false;
        ctx->tx_credit = LINK_TX_CREDIT_DEFAULT;
        usb_sync_cancel(ctx);
        /* 排队里的旧按键报告对已经断掉的链路毫无意义。 */
        ctx->pending_head = 0u;
        ctx->pending_count = 0u;
        uart_link_clear_raw(&app_get_context()->uart_link);
        ctx->adv_start_pending = false;
        ctx->adv_undirect = false;
        ctx->adv_undirect_at_ms = 0u;
        if (ctx->device->is_offline) {
            ctx->device->link_state = LINK_STATE_OFFLINE;
            break;
        }
        ctx->device->link_state = LINK_STATE_IDLE;
        if (ctx->device->mode == DEVICE_MODE_BLE) {
                        /*
             * 断链会回落到「回连」—— 但只在没别的东西被请求过的时候。
             * PAIR / CLEAR_BONDING / SET_CHANNEL 都是先拆链路再设自己的意图，
             * 而这个事件是异步到达的，
             * 所以无条件覆写会静默取消掉每一个配对请求
             * （「按 BT3 再配对」最后变成了一次普通的回连广播）。
             * NONE 是唯一需要这个回落的状态。
             */
            if (ctx->device->link_intent == LINK_INTENT_NONE) {
                ctx->device->link_intent = LINK_INTENT_RECONNECT;
            }
        }
        (void)link_controller_start_advertising(ctx);
        break;

    case LINK_GAP_EVT_PARAM_UPDATED:
        break;
    case LINK_GAP_EVT_PARAM_REJECTED:
        break;
    default:
        break;
    }
}

/*
 * 名称字符串归主控所有；RF 只检查它是不是主控真能显示出来的东西。
 * 控制字符会把每个扫描端的字符串处理搞乱，
 * 而一个全是空格的名字根本不算名字。
 */
/* ------------------------------ BLE 设备名称 ------------------------------ */

/**
  * @fn      ble_name_is_printable
  * @brief   检查名称字节是否全为可打印 ASCII 且至少包含一个非空格可见字符。
  * @param   text: 名称字节流
  * @param   length: 字节数
  * @retval  true: 名称合法可显示；false: 含控制字符或全为空格
  */
static bool ble_name_is_printable(const uint8_t *text, uint8_t length)
{
    uint8_t i;
    bool has_visible = false;

    for (i = 0u; i < length; ++i) {
        if (text[i] < 0x20u || text[i] > 0x7Eu) {
            return false;
        }
        if (text[i] != (uint8_t)' ') {
            has_visible = true;
        }
    }
    return has_visible;
}

/*
 * 应用 SET_BLE_NAME。param_len == 0 表示恢复出厂默认。
 * 请求格式不对、或后端拒绝了它，都返回 false；
 * 这种情况下原来的名称继续生效，不存在半应用状态。
 */
/**
  * @fn      link_controller_apply_ble_name
  * @brief   校验并应用 SET_BLE_NAME 命令携带的新设备名，param_len 为 0 时恢复默认名。
  * @param   ctx: 链路上下文
  * @param   frame: 收到的 V2 命令帧
  * @param   param_len: 命令参数个数（名称长度）
  * @retval  true: 名称已生效；false: 请求非法或后端拒绝（原名称保持不变）
  */
static bool link_controller_apply_ble_name(link_context_t *ctx,
                                           const protocol_v2_frame_t *frame,
                                           uint8_t param_len)
{
    char name[PROTOCOL_V2_BLE_NAME_MAX + 1u];

    if (param_len > PROTOCOL_V2_BLE_NAME_MAX) {
        RF_V2_DBG_W("[RF][LINK] name rejected: %d bytes, max %d\r\n",
                    (int)param_len, (int)PROTOCOL_V2_BLE_NAME_MAX);
        return false;
    }
    if ((uint16_t)frame->payload_len < (uint16_t)(2u + param_len)) {
        RF_V2_DBG_W("[RF][LINK] name rejected: payload %d < %d\r\n",
                    (int)frame->payload_len, (int)(2u + param_len));
        return false;
    }
    if (param_len == 0u) {
        RF_V2_DBG_I("[RF][LINK] name reset to default\r\n");
        return ctx->ble->set_device_name(NULL, 0u);
    }
    if (!ble_name_is_printable(&frame->payload[2], param_len)) {
        RF_V2_DBG_W("[RF][LINK] name rejected: non-printable byte\r\n");
        return false;
    }
    memcpy(name, &frame->payload[2], param_len);
    name[param_len] = '\0';
    if (!ctx->ble->set_device_name(name, param_len)) {
        RF_V2_DBG_W("[RF][LINK] name rejected: backend refused '%s'\r\n", name);
        return false;
    }
    RF_V2_DBG_I("[RF][LINK] name applied '%s'\r\n", name);
    return true;
}

#define RF_TEST_MODE_CW         1u
#define RF_TEST_MIN_DURATION_MS 100u
#define RF_TEST_MAX_DURATION_MS 60000u
#define RF_TEST_RESET_DELAY_MS  150u

static const int8_t s_rf_power_levels[] = {
    -10, -4, -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10,
};

/* ------------------------------ 射频测试 ------------------------------ */

/**
  * @fn      select_rf_power
  * @brief   从支持的功率档位表里选取最接近请求值的可用档位。
  * @param   requested: 主控请求的功率（dBm）
  * @param   actual: 输出实际选中的档位（dBm）
  * @retval  true: 选取成功（始终成功）
  */
static bool select_rf_power(int8_t requested, int8_t *actual)
{
    uint8_t i;
    uint8_t best = 0u;
    uint8_t distance = 255u;

    for (i = 0u; i < (uint8_t)(sizeof(s_rf_power_levels) /
                               sizeof(s_rf_power_levels[0])); ++i) {
        uint8_t d = (uint8_t)(s_rf_power_levels[i] > requested ?
                              s_rf_power_levels[i] - requested :
                              requested - s_rf_power_levels[i]);
        if (d < distance) {
            distance = d;
            best = i;
        }
    }
    *actual = s_rf_power_levels[best];
    return true;
}

/**
  * @fn      rf_frequency_mhz
  * @brief   把射频测试通道号换算为对应的中心频率（MHz）。
  * @param   channel: 通道号，37/38/39 为 BLE 广播信道，其余为 0..39 的数据信道
  * @retval  对应中心频率（MHz）
  */
static uint16_t rf_frequency_mhz(uint8_t channel)
{
    if (channel == 37u) {
        return 2402u;
    }
    if (channel == 38u) {
        return 2426u;
    }
    if (channel == 39u) {
        return 2480u;
    }
    if (channel <= 10u) {
        return (uint16_t)(2404u + 2u * channel);
    }
    return (uint16_t)(2406u + 2u * channel);
}

/**
  * @fn      rf_test_finish
  * @brief   结束射频测试：停止测试发射，置延迟复位挂起并清理链路状态。
  * @param   ctx: 链路上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  None
  */
static void rf_test_finish(link_context_t *ctx, uint32_t now_ms)
{
    if (!ctx->rf_test_active) {
        return;
    }
    if (ctx->hal != NULL && ctx->hal->rf_test != NULL &&
        ctx->hal->rf_test->stop != NULL) {
        ctx->hal->rf_test->stop();
    }
    ctx->rf_test_active = false;
    ctx->rf_test_reset_pending = true;
    ctx->rf_test_reset_at_ms = now_ms + RF_TEST_RESET_DELAY_MS;
    ctx->device->link_state = LINK_STATE_IDLE;
    ctx->is_link_encrypted = false;
}

/**
  * @fn      rf_test_start
  * @brief   启动指定模式/通道/功率与持续时间的射频测试，测试期间独占射频。
  * @param   ctx: 链路上下文
  * @param   mode: 测试模式，目前仅支持 RF_TEST_MODE_CW
  * @param   channel: 测试通道号（0..39）
  * @param   requested_power: 请求功率（-10..10 dBm）
  * @param   duration_ms: 测试持续时间（100..60000 ms）
  * @retval  true: 射频测试已启动；false: 参数非法、正在测试或启动失败
  */
static bool rf_test_start(link_context_t *ctx, uint8_t mode, uint8_t channel,
                          int8_t requested_power, uint16_t duration_ms)
{
    int8_t actual_power;
    uint32_t now_ms;

    if (ctx->rf_test_active || ctx->rf_test_reset_pending ||
        mode != RF_TEST_MODE_CW || channel >= 40u ||
        requested_power < -10 || requested_power > 10 ||
        duration_ms < RF_TEST_MIN_DURATION_MS ||
        duration_ms > RF_TEST_MAX_DURATION_MS ||
        ctx->hal == NULL || ctx->hal->rf_test == NULL ||
        ctx->hal->rf_test->start_cw == NULL ||
        ctx->hal->system == NULL || ctx->hal->system->get_tick_ms == NULL) {
        return false;
    }
    (void)select_rf_power(requested_power, &actual_power);
    now_ms = ctx->hal->system->get_tick_ms();

    /* 自动释放按键、断链、停广播并清空待发队列，再独占射频。 */
    diag_tag(ctx, 5u);
    (void)link_controller_release_all_reports(ctx);
    ctx->pending_head = 0u;
    ctx->pending_count = 0u;
    uart_link_clear_raw(&app_get_context()->uart_link);
    (void)link_controller_stop_advertising(ctx);
    (void)link_controller_disconnect(ctx);
    ctx->device->link_state = LINK_STATE_IDLE;
    ctx->is_link_encrypted = false;
    if (!ctx->hal->rf_test->start_cw(channel, actual_power)) {
        (void)link_controller_start_advertising(ctx);
        return false;
    }
    ctx->rf_test_active = true;
    ctx->rf_test_mode = mode;
    ctx->rf_test_channel = channel;
    ctx->rf_test_power_dbm = actual_power;
    ctx->rf_test_deadline_ms = now_ms + duration_ms;
    return true;
}

/**
  * @fn      rf_test_status
  * @brief   按协议格式填充射频测试状态载荷（活动标志、模式、通道、频率、功率、剩余时间）。
  * @param   ctx: 链路上下文
  * @param   payload: 输出缓冲区，长度 9 字节
  * @retval  true: 测试进行中；false: 当前无活动测试（载荷清零）
  */
static bool rf_test_status(link_context_t *ctx, uint8_t payload[9])
{
    uint32_t now_ms = ctx->hal->system->get_tick_ms();
    uint32_t remaining = 0u;

    memset(payload, 0, 9u);
    if (!ctx->rf_test_active) {
        return false;
    }
    remaining = ctx->rf_test_deadline_ms - now_ms;
    if (remaining > 0xFFFFu) {
        remaining = 0xFFFFu;
    }
    payload[0] = 1u;
    payload[1] = ctx->rf_test_mode;
    payload[2] = ctx->rf_test_channel;
    payload[3] = (uint8_t)(rf_frequency_mhz(ctx->rf_test_channel) & 0xFFu);
    payload[4] = (uint8_t)(rf_frequency_mhz(ctx->rf_test_channel) >> 8);
    payload[5] = (uint8_t)ctx->rf_test_power_dbm;
    payload[6] = (uint8_t)(remaining & 0xFFu);
    payload[7] = (uint8_t)(remaining >> 8);
    payload[8] = 0u;
    return true;
}

/* ------------------------------ V2 命令处理 ------------------------------ */

/**
  * @fn      link_controller_handle_command
  * @brief   分派并执行主控下发的 V2 命令（模式、通道、重连、配对、清绑定、睡眠、
  *          离线、复位、电量上报开关、出厂复位、改名、射频测试等）。
  * @param   ctx: 链路上下文
  * @param   frame: 收到的 V2 命令帧
  * @retval  true: 命令已受理；false: 帧非法、本控制器不支持或执行失败
  * @note    射频测试期间只允许停止测试、查询测试状态、查询状态与复位命令。
  */
bool link_controller_handle_command(link_context_t *ctx, const protocol_v2_frame_t *frame)
{
    uint8_t command_id;
    uint8_t param;
    uint8_t param_len;
    bool restart_adv = false;

    if (ctx == NULL || frame == NULL || frame->payload_len < 2u) {
        return false;
    }
    command_id = frame->payload[0];
        /*
     * 已受理软复位就不要继续吃命令：
     * 复位是异步的（先落盘、再等串口空闲），这时执行的命令会被随即到来的复位抹掉，
     * 主控却已经收到 ACK —— 表现为「命令成功但没生效」。
     * 这里统一回 LINK_UNAVAILABLE（可重试），让主控等复位完成后再发。
     */
    if (ctx->need_reset && command_id != PROTOCOL_V2_CMD_RESET) {
        return false;
    }
    if ((ctx->rf_test_active || ctx->rf_test_reset_pending) &&
        command_id != PROTOCOL_V2_CMD_RF_TEST_STOP &&
        command_id != PROTOCOL_V2_CMD_RF_TEST_GET_STATUS &&
        command_id != PROTOCOL_V2_CMD_GET_STATUS &&
        command_id != PROTOCOL_V2_CMD_RESET) {
        return false; /* 射频测试期间独占，禁止其它无线配置或模式切换。 */
    }
        /*
     * V2 的 COMMAND 载荷是 [command_id][param_len][params...]；
     * payload[1] 是参数个数，不是第一个参数。
     * 直接读 payload[1] 会让每一条 SET_CHANNEL 都「切到通道 1」
     * （那个常量 param_len 恰好是 1），
     * 于是 BT1/BT3 从未真正生效 ——
     * 只有 0 → 1 那种情况看着是对的，因为目标通道正好等于 param_len。
     */
    param_len = frame->payload[1];
    param = (frame->payload_len >= 3u) ? frame->payload[2] : 0u;
    g_link_dbg_cmd_id = command_id;
    g_link_dbg_cmd_param = param;
    RF_V2_DBG_I("[RF][LINK] command id=%d param_len=%d param=%d seq=%d len=%d\r\n",
                (int)command_id, (int)param_len, (int)param, (int)frame->seq,
                (int)frame->payload_len);

    switch ((protocol_v2_command_id_t)command_id) {
    case PROTOCOL_V2_CMD_SET_MODE: {
        device_mode_t target_mode =
            (param <= DEVICE_MODE_USB) ? (device_mode_t)param : DEVICE_MODE_BLE;
        /*
         * 模式没变就不再复位：软复位是异步的（先落盘、再等串口空闲），
         * 期间主控看到的仍是旧链路状态，紧跟其后的命令会落进复位的空窗里丢掉。
         * 需要强制重启时用 RESET(0x37)。
         */
        if (target_mode == ctx->device->mode && !ctx->need_reset) {
            return true;
        }
        (void)link_controller_release_all_reports(ctx);
        ctx->pending_head = 0u;
        ctx->pending_count = 0u;
        uart_link_clear_raw(&app_get_context()->uart_link);
        ctx->device->mode = target_mode;
        ctx->device->link_intent = LINK_INTENT_RECONNECT;
        ctx->need_save_config = true;
        ctx->need_reset = true;
        /* 保存和复位已受理，无需用即将废弃的后端重开广播。 */
        return true;
    }
    case PROTOCOL_V2_CMD_SET_CHANNEL:
        diag_tag(ctx, 6u);
        (void)link_controller_release_all_reports(ctx);
        ctx->pending_head = 0u;
        ctx->pending_count = 0u;
        uart_link_clear_raw(&app_get_context()->uart_link);
        (void)link_controller_disconnect(ctx);
        ctx->device->is_offline = false;
        if (ctx->device->link_state == LINK_STATE_OFFLINE) {
            ctx->device->link_state = LINK_STATE_IDLE;
        }
        ctx->device->channel = (param < LINK_CHANNEL_COUNT) ? param : 0u;
        ctx->device->link_intent = LINK_INTENT_RECONNECT;
        ctx->need_save_config = true;
                /*
         * 这里不复位。通道只决定广播地址，
         * 而那个地址在每次开始广播时本来就会被重新编程
         * （BLE 后端里的 gap_address_set_running）。
         * 以前靠重启来应用它，结果把主控紧跟 SET_CHANNEL 发来的
         * PAIR／短动作吞掉了：那一帧到达时模块还在重新启动，
         * 于是「切到 BT3 并配对」静默变成了「切到 BT3」。
         */
        restart_adv = true;
        break;
    case PROTOCOL_V2_CMD_RECONNECT:
        diag_tag(ctx, 7u);
        (void)link_controller_release_all_reports(ctx);
        (void)link_controller_disconnect(ctx);
        ctx->device->is_offline = false;
        if (ctx->device->link_state == LINK_STATE_OFFLINE) {
            ctx->device->link_state = LINK_STATE_IDLE;
        }
        ctx->device->link_intent = LINK_INTENT_RECONNECT;
        ctx->need_save_config = true;
        restart_adv = true;
        break;
    case PROTOCOL_V2_CMD_PAIR:
        diag_tag(ctx, 8u);
        (void)link_controller_release_all_reports(ctx);
        (void)link_controller_disconnect(ctx);
        ctx->device->is_offline = false;
        if (ctx->device->link_state == LINK_STATE_OFFLINE) {
            ctx->device->link_state = LINK_STATE_IDLE;
        }
        ctx->device->link_intent = LINK_INTENT_PAIRING;
        ctx->need_save_config = true;
        restart_adv = true;
        break;
    case PROTOCOL_V2_CMD_CLEAR_BONDING:
        ctx->device->link_intent = LINK_INTENT_RECONNECT;
        if (ctx->ble != NULL && ctx->ble->delete_all_bonds != NULL) {
            (void)ctx->ble->delete_all_bonds();
        }
        /* V1 的 C3 会同时清掉 BLE 槽位和 Dongle bond 记录。 */
        if (ctx->dongle != NULL && ctx->dongle->clear_bond_info != NULL) {
            (void)ctx->dongle->clear_bond_info();
        } else {
            bond_store_clear_dongle();
        }
                /*
         * 这里刻意不复位地址代数。
         * 清 bond 之后必然紧跟一次全新配对，而那次配对广播的是「代数 + 1」：
         * 保住当前代数，才能保证主控看到的是一个它从未绑定过的 MAC。
         * 复位到 0 会让下一次配对复用一个主控手里还留着密钥的地址。
         */
        ctx->need_save_config = true;
        ctx->need_reset = true;
        /* 保存和复位已受理，无需用即将废弃的后端重开广播。 */
        return true;
    case PROTOCOL_V2_CMD_SLEEP:
        diag_tag(ctx, 3u);
                /*
         * 睡眠／离线必须「停止」广播并断开当前链路，否则空中仍连着主机、
         * 软件状态却变成 OFFLINE，后续无法通过 SET_OFFLINE(0) 正常重连。
         * 要在 stop_advertising() 之后再设 OFFLINE，
         * 否则它那句 ADVERTISING→IDLE 的回落会把 OFFLINE 覆盖掉。
         */
        (void)link_controller_release_all_reports(ctx);
        (void)link_controller_disconnect(ctx);
        (void)link_controller_stop_advertising(ctx);
        ctx->device->is_offline = true;
        ctx->is_link_encrypted = false;
        ctx->device->link_state = LINK_STATE_OFFLINE;
        break;
    case PROTOCOL_V2_CMD_SET_OFFLINE:
        (void)link_controller_release_all_reports(ctx);
        if (param != 0u) {
            diag_tag(ctx, 4u);
            (void)link_controller_disconnect(ctx);
            (void)link_controller_stop_advertising(ctx);
            ctx->device->is_offline = true;
            ctx->is_link_encrypted = false;
            ctx->device->link_state = LINK_STATE_OFFLINE;
        } else {
            ctx->device->is_offline = false;
            ctx->device->link_intent = LINK_INTENT_RECONNECT;
            ctx->device->link_state = LINK_STATE_IDLE;
            restart_adv = true; /* 交由末尾统一 stop + start */
        }
        break;
    case PROTOCOL_V2_CMD_RESET:
        if (ctx->rf_test_active) {
            rf_test_finish(ctx, ctx->hal->system->get_tick_ms());
            return true;
        }
        (void)link_controller_release_all_reports(ctx);
        ctx->need_reset = true;
        break;
    case PROTOCOL_V2_CMD_SET_BLE_BATTERY_REPORT:
        if (param > 1u) {
            return false;
        }
        ctx->ble_battery_report_enabled = (param != 0u);
        if (!ctx->ble_battery_report_enabled) {
            ctx->battery_report_pending = false;
        } else if (ctx->device->battery_percent <= 100u) {
            ctx->pending_battery_percent = ctx->device->battery_percent;
            ctx->battery_report_pending = true;
            battery_report_flush(ctx);
        }
        return true;
    case PROTOCOL_V2_CMD_FACTORY_RESET:
        (void)link_controller_release_all_reports(ctx);
        ctx->pending_head = 0u;
        ctx->pending_count = 0u;
        uart_link_clear_raw(&app_get_context()->uart_link);
        ctx->battery_report_pending = false;
        ctx->usb_config_active = false;
        ctx->usb_config_completed = false;
        ctx->usb_config_internal = false;
        ctx->usb_sync_armed = false;
        ctx->usb_sync_done = false;
        ctx->usb_sync_step = 0u;
        ctx->need_save_config = false;
        ctx->factory_reset_pending = true;
        return true;
    case PROTOCOL_V2_CMD_SET_BLE_NAME:
        if (ctx->ble == NULL || ctx->ble->set_device_name == NULL) {
            RF_V2_DBG_W("[RF][LINK] SET_BLE_NAME unsupported in mode=%d\r\n",
                        (int)ctx->device->mode);
            return false;
        }
                /*
         * 改名是载荷变了，不是链路变了：不要断链。
         * 只有在本来就在广播时才重开广播 ——
         * 链接着的时候调 start_advertising 会把 link_state 翻成
         * ADVERTISING，给主控报一个错误的状态。
         * 已连接时 GATT 名称已经更新过了，
         * 下一次广播会自己带上新的载荷。
         */
        if (!link_controller_apply_ble_name(ctx, frame, param_len)) {
            return false;
        }
        restart_adv = (ctx->device->link_state == LINK_STATE_ADVERTISING);
        break;
    case PROTOCOL_V2_CMD_GET_STATUS:
        /* 状态查询不能扰动广播状态。 */
        return true;
    case PROTOCOL_V2_CMD_RF_TEST_START:
        return rf_test_start(ctx, frame->payload[2], frame->payload[3],
                             (int8_t)frame->payload[4],
                             (uint16_t)((uint16_t)frame->payload[5] |
                                        ((uint16_t)frame->payload[6] << 8)));
    case PROTOCOL_V2_CMD_RF_TEST_STOP:
        if (ctx->rf_test_active) {
            rf_test_finish(ctx,
                ctx->hal->system->get_tick_ms());
        }
        return true;
    case PROTOCOL_V2_CMD_RF_TEST_GET_STATUS: {
        uint8_t status_payload[9];

        (void)rf_test_status(ctx, status_payload);
        return uart_link_send_rf_test_status(&app_get_context()->uart_link,
                                             status_payload);
    }
    default:
        return false; /* 非本控制器负责的命令不能静默受理。 */
    }

    if (!restart_adv) {
        return true;
    }
    (void)link_controller_stop_advertising(ctx);
    return link_controller_start_advertising(ctx);
}

/*
 * 底层发送：把一份报告推给当前后端并消耗一个信用。
 * 只有后端失败才返回 false，好让调用方决定是否排队。
 */
/* ------------------------------ HID 报告发送与排队 ------------------------------ */

/**
  * @fn      send_report_now
  * @brief   立即把一份报告交给当前后端发送，并在成功后消耗一个发送信用。
  * @param   ctx: 链路上下文
  * @param   report_id: 传输层报告标识（BLE 为 report-info 索引，Dongle 为逻辑 ID）
  * @param   data: 报告数据
  * @param   length: 数据长度
  * @retval  true: 后端发送成功；false: 后端不可用或发送失败
  */
static bool send_report_now(link_context_t *ctx, uint8_t report_id,
                            const uint8_t *data, uint16_t length)
{
    bool ok;

    if (ctx->device->mode == DEVICE_MODE_BLE) {
        if (ctx->ble == NULL || ctx->ble->send_report == NULL) {
            return false;
        }
        ok = ctx->ble->send_report(report_id, data, length);
    } else {
        if (ctx->dongle == NULL || ctx->dongle->send_report == NULL) {
            return false;
        }
        ok = ctx->dongle->send_report(data, length);
    }
    if (!ok) {
        return false;
    }
    if (ctx->tx_credit > 0u) {
        --ctx->tx_credit;
    }
    ctx->device->active_report_id = report_id;
    return true;
}

/*
 * 链路还接不了的时候先把报告排进队列。有界队列：
 * 满时拒绝新报告并计数，不覆盖已接收的 RAW 或释放报告。
 */
/**
  * @fn      pending_enqueue
  * @brief   把一份报告追加到有界待发队列尾部。
  * @param   ctx: 链路上下文
  * @param   report_id: 传输层报告标识
  * @param   data: 报告数据
  * @param   length: 数据长度
  * @retval  true: 入队成功；false: 超长或队列已满（溢出计数加一）
  */
static bool pending_enqueue(link_context_t *ctx, uint8_t report_id,
                            const uint8_t *data, uint16_t length)
{
    link_pending_report_t *slot;

    if (length > LINK_PENDING_REPORT_DATA_MAX) {
        return false;
    }
    if (ctx->pending_count >= LINK_PENDING_REPORT_DEPTH) {
        ++g_link_pending_overflow;
        return false;
    }
    slot = &ctx->pending[(uint8_t)((ctx->pending_head + ctx->pending_count) %
                                   LINK_PENDING_REPORT_DEPTH)];
    slot->report_id = report_id;
    slot->length = (uint8_t)length;
    if (length > 0u) {
        memcpy(slot->data, data, length);
    }
    ++ctx->pending_count;
    RF_V2_DBG_I("[RF][LINK] pending enqueue report_id=%d len=%d count=%d\r\n",
                (int)report_id, (int)length, (int)ctx->pending_count);
    return true;
}

/* 报告链路可用性判据。入队(send_prepared_report)与出队(pending_flush)必须
   使用同一套条件，否则未加密的 BLE 链路会在 TX-complete 触发 flush 时
   把本应挂起的报告提前发出。 */
/**
  * @fn      is_report_link_ready
  * @brief   判断报告链路当前是否可用：已连接，且 BLE 模式下必须已完成加密。
  * @param   ctx: 链路上下文
  * @retval  true: 链路可用；false: 不可发送报告
  */
static bool is_report_link_ready(const link_context_t *ctx)
{
    if (ctx->device->link_state != LINK_STATE_CONNECTED) {
        return false;
    }
    if (ctx->device->mode == DEVICE_MODE_BLE && !ctx->is_link_encrypted) {
        return false;
    }
    return true;
}

/* 链路已连接且还有信用时，把排队的报告冲出去。 */
/**
  * @fn      pending_flush
  * @brief   在链路可用且有发送信用时，按 FIFO 顺序把排队报告尽可能送出。
  * @param   ctx: 链路上下文
  * @retval  None
  */
static void pending_flush(link_context_t *ctx)
{
    while (ctx->pending_count > 0u && ctx->tx_credit > 0u &&
           is_report_link_ready(ctx)) {
        link_pending_report_t *slot = &ctx->pending[ctx->pending_head];
        if (!send_report_now(ctx, slot->report_id, slot->data, slot->length)) {
            break; /* 后端忙；等下一次发送完成再试 */
        }
        ctx->pending_head = (uint8_t)((ctx->pending_head + 1u) % LINK_PENDING_REPORT_DEPTH);
        --ctx->pending_count;
        RF_V2_DBG_I("[RF][LINK] pending flush report_id=%d count=%d\r\n",
                    (int)slot->report_id, (int)ctx->pending_count);
    }
}

/*
 * 电量上报由主控授权，且只发一次。
 * RF 从不产生周期性电量通知；
 * 它只转发主控通过 SET_BATTERY_STATUS 写回来的那个百分比。
 */
/* ------------------------------ 电量上报 ------------------------------ */

/**
  * @fn      notify_battery_now
  * @brief   立即向当前后端发送一次电量百分比通知，Dongle 模式下会消耗一个发送信用。
  * @param   ctx: 链路上下文
  * @param   percent: 电量百分比（0..100）
  * @retval  true: 通知已发出；false: 后端不可用、无信用或发送失败
  */
static bool notify_battery_now(link_context_t *ctx, uint8_t percent)
{
    if (ctx->device->mode == DEVICE_MODE_BLE) {
        if (ctx->ble == NULL || ctx->ble->notify_battery == NULL) {
            return false;
        }
        return ctx->ble->notify_battery(percent);
    }
    if (ctx->device->mode == DEVICE_MODE_DONGLE) {
        if (ctx->dongle == NULL || ctx->dongle->notify_battery == NULL) {
            return false;
        }
        if (ctx->tx_credit == 0u || !ctx->dongle->notify_battery(percent)) {
            return false;
        }
        --ctx->tx_credit;
        return true;
    }
    return false; /* USB 模式没有无线电量通道 */
}

/**
  * @fn      battery_report_flush
  * @brief   条件满足时把挂起的电量上报发出去（BLE 需已加密且开关打开，Dongle 需已连接）。
  * @param   ctx: 链路上下文
  * @retval  None
  */
static void battery_report_flush(link_context_t *ctx)
{
    if (!ctx->battery_report_pending ||
        ctx->device->link_state != LINK_STATE_CONNECTED) {
        return;
    }
    if (ctx->device->mode == DEVICE_MODE_BLE && !ctx->ble_battery_report_enabled) {
        ctx->battery_report_pending = false;
        return;
    }
        /*
     * 加密之前 BLE GATT 通知不可用。
     * Dongle 在这套固件里没有单独的加密事件，所以 CONNECTED 就够。
     */
    if (ctx->device->mode == DEVICE_MODE_BLE && !ctx->is_link_encrypted) {
        RF_V2_DBG_I("[RF][LINK] battery notify deferred: BLE not encrypted\r\n");
        return;
    }
    RF_V2_DBG_I("[RF][LINK] battery notify mode=%d percent=%d\r\n",
                (int)ctx->device->mode, (int)ctx->pending_battery_percent);
    if (notify_battery_now(ctx, ctx->pending_battery_percent)) {
        ctx->battery_report_pending = false;
    } else {
        RF_V2_DBG_W("[RF][LINK] battery notify failed mode=%d percent=%d\r\n",
                    (int)ctx->device->mode, (int)ctx->pending_battery_percent);
    }
}

/**
  * @fn      link_controller_report_battery
  * @brief   记录主控写回的电量百分比并尝试立即上报，条件不满足时挂起待后续触发。
  * @param   ctx: 链路上下文
  * @param   percent: 电量百分比（0..100）
  * @retval  true: 已受理；false: 参数非法
  */
bool link_controller_report_battery(link_context_t *ctx, uint8_t percent)
{
    if (ctx == NULL || percent > 100u) {
        return false;
    }
    ctx->pending_battery_percent = percent;
    ctx->battery_report_pending = true;
    battery_report_flush(ctx);
    return true;
}

/**
  * @fn      link_controller_flush_battery_report
  * @brief   外部入口：尝试冲刷一次挂起的电量上报。
  * @param   ctx: 链路上下文
  * @retval  None
  */
void link_controller_flush_battery_report(link_context_t *ctx)
{
    if (ctx != NULL) {
        battery_report_flush(ctx);
    }
}

/* V2 逻辑报告 ID → 原 profile 使用的 BLE report-info 索引。 */
/**
  * @fn      ble_report_info_id
  * @brief   把 V2 逻辑报告 ID 映射为 BLE profile 使用的 report-info 索引。
  * @param   report_id: V2 逻辑报告 ID（1..6）
  * @retval  对应的 report-info 索引，未知 ID 返回 0xFF
  */
static uint8_t ble_report_info_id(uint8_t report_id)
{
    switch (report_id) {
    case 1u: return 0u; /* 6KRO 键盘 */
    case 2u: return 5u; /* NKEY 全键无冲 */
    case 3u: return 2u; /* 鼠标 */
    case 4u: return 3u; /* 多媒体 */
    case 5u: return 4u; /* 系统键／电源 */
    case 6u: return 6u; /* 独立 RAW HID 服务 */
    default: return 0xFFu;
    }
}

/**
  * @fn      prepare_outgoing_report
  * @brief   把一份逻辑 HID 报告编码为当前传输模式的线上格式：
  *          BLE 保持原始载荷，Dongle 封装为 V2 HID_INPUT/RAW 帧。
  * @param   ctx: 链路上下文
  * @param   logical_report_id: V2 逻辑报告 ID（1..6）
  * @param   data: 原始报告数据
  * @param   length: 报告长度，必须与该逻辑 ID 的固定长度一致
  * @param   transport_id: 输出传输层报告标识
  * @param   out: 输出编码缓冲区
  * @param   out_length: 输出编码后长度
  * @retval  true: 编码成功；false: 参数非法、模式不支持或编码失败
  */
static bool prepare_outgoing_report(link_context_t *ctx,
                                    uint8_t logical_report_id,
                                    const uint8_t *data,
                                    uint16_t length,
                                    uint8_t *transport_id,
                                    uint8_t *out,
                                    uint16_t *out_length)
{
    static uint8_t wireless_seq;
    protocol_v2_frame_t frame;

    static const uint8_t report_lengths[] = {8u, 31u, 4u, 2u, 1u, PROTOCOL_V2_RAW_SIZE};

    if (logical_report_id < 1u || logical_report_id > 6u ||
        length != report_lengths[logical_report_id - 1u]) {
        return false;
    }
    if (data == NULL || length == 0u || transport_id == NULL ||
        out == NULL || out_length == NULL) {
        return false;
    }
    if (ctx->device->mode == DEVICE_MODE_BLE) {
        *transport_id = ble_report_info_id(logical_report_id);
        if (*transport_id == 0xFFu || length > LINK_PENDING_REPORT_DATA_MAX) {
            return false;
        }
        memcpy(out, data, length);
        *out_length = length;
        return true;
    }
    if (ctx->device->mode == DEVICE_MODE_DONGLE) {
        memset(&frame, 0, sizeof(frame));
        frame.seq = wireless_seq++;
        if (logical_report_id == 6u) {
            frame.type = PROTOCOL_V2_TYPE_RAW;
            frame.payload_len = PROTOCOL_V2_RAW_SIZE;
            memcpy(frame.payload, data, length);
        } else {
            if (length > PROTOCOL_V2_MAX_PAYLOAD - 3u) {
                return false;
            }
            frame.type = PROTOCOL_V2_TYPE_HID_INPUT;
            frame.payload_len = (uint8_t)(length + 3u);
            frame.payload[0] = logical_report_id;
            frame.payload[1] = 0u;
            frame.payload[2] = (uint8_t)length;
            memcpy(&frame.payload[3], data, length);
        }
        *out_length = protocol_v2_encode(&frame, out, LINK_PENDING_REPORT_DATA_MAX);
        *transport_id = logical_report_id;
        return *out_length != 0u;
    }
    return false;
}

/**
  * @fn      send_prepared_report
  * @brief   发送已编码的报告：链路不可用或信用不足时按需排队，否则直接发送。
  * @param   ctx: 链路上下文
  * @param   transport_id: 传输层报告标识
  * @param   data: 已编码的报告数据
  * @param   length: 数据长度
  * @param   ignore_credit: true: 绕过信用与排队（用于按键释放报告）
  * @retval  true: 已发送或已入队；false: 模式不支持、参数非法或被丢弃
  */
static bool send_prepared_report(link_context_t *ctx, uint8_t transport_id,
                                 const uint8_t *data, uint16_t length,
                                 bool ignore_credit)
{
    if (ctx == NULL || data == NULL || ctx->device->mode == DEVICE_MODE_USB ||
        ctx->rf_test_active || ctx->rf_test_reset_pending) {
        return false;
    }
    if (!is_report_link_ready(ctx)) {
                /*
         * 没有可用链路（离线，或 BLE 还没加密）：先排队，等连上再送。
         * 离线期间的「释放全部按键」直接丢弃。
         */
        if (ignore_credit) {
            return false;
        }
        return pending_enqueue(ctx, transport_id, data, length);
    }
    if (!ignore_credit && ctx->tx_credit == 0u) {
                /*
         * 信用耗尽：排队而不是丢弃，
         * 这样主控那边收到的 ACK 才不是假话，报告也不会丢。
         */
        return pending_enqueue(ctx, transport_id, data, length);
    }
    if (ctx->pending_count > 0u ||
        !send_report_now(ctx, transport_id, data, length)) {
        return !ignore_credit && pending_enqueue(ctx, transport_id, data, length);
    }
    return true;
}

/**
  * @fn      send_hid_report_internal
  * @brief   编码并发送一份逻辑 HID 报告的内部统一入口。
  * @param   ctx: 链路上下文
  * @param   report_id: V2 逻辑报告 ID（1..6）
  * @param   data: 原始报告数据
  * @param   length: 报告长度
  * @param   ignore_credit: true: 绕过信用与排队
  * @retval  true: 已发送或已入队；false: 失败
  */
static bool send_hid_report_internal(link_context_t *ctx, uint8_t report_id,
                                     const uint8_t *data, uint16_t length,
                                     bool ignore_credit)
{
    uint8_t outgoing[LINK_PENDING_REPORT_DATA_MAX];
    uint8_t transport_id;
    uint16_t outgoing_len;

    if (ctx == NULL || data == NULL || ctx->device->mode == DEVICE_MODE_USB) {
        return false;
    }
    if (!prepare_outgoing_report(ctx, report_id, data, length,
                                 &transport_id, outgoing, &outgoing_len)) {
        return false;
    }
    return send_prepared_report(ctx, transport_id, outgoing, outgoing_len, ignore_credit);
}

/**
  * @fn      link_controller_send_hid_report
  * @brief   对外接口：发送一份逻辑 HID 输入报告（参与信用与排队管理）。
  * @param   ctx: 链路上下文
  * @param   report_id: V2 逻辑报告 ID（1..6）
  * @param   data: 原始报告数据
  * @param   length: 报告长度
  * @retval  true: 已发送或已入队；false: 失败
  */
bool link_controller_send_hid_report(link_context_t *ctx, uint8_t report_id,
                                     const uint8_t *data, uint16_t length)
{
    return send_hid_report_internal(ctx, report_id, data, length, false);
}

/**
  * @fn      link_controller_release_all_reports
  * @brief   向所有报告通道发送全零的「释放全部按键」报告，绕过信用保证不被拥塞卡住。
  * @param   ctx: 链路上下文
  * @retval  true: 全部释放报告均已发出或已入队；false: 至少一路失败
  */
bool link_controller_release_all_reports(link_context_t *ctx)
{
    static const uint8_t release_6kro[8] = {0};
    static const uint8_t release_nkey[31] = {0};
    static const uint8_t release_mouse[4] = {0};
    static const uint8_t release_consumer[2] = {0};
    static const uint8_t release_system[1] = {0};
    bool ok = true;

    /* 释放报告绕过信用，拥塞的链路永远不能把按键卡住。 */
    ok &= send_hid_report_internal(ctx, 1u, release_6kro, sizeof(release_6kro), true);
    ok &= send_hid_report_internal(ctx, 2u, release_nkey, sizeof(release_nkey), true);
    ok &= send_hid_report_internal(ctx, 3u, release_mouse, sizeof(release_mouse), true);
    ok &= send_hid_report_internal(ctx, 4u, release_consumer, sizeof(release_consumer), true);
    ok &= send_hid_report_internal(ctx, 5u, release_system, sizeof(release_system), true);
    return ok;
}

/**
  * @fn      link_controller_on_tx_complete
  * @brief   发送完成回调：归还一个发送信用，并尝试冲刷待发报告与电量上报。
  * @param   ctx: 链路上下文
  * @retval  None
  */
void link_controller_on_tx_complete(link_context_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    if (ctx->tx_credit < LINK_TX_CREDIT_DEFAULT) {
        ++ctx->tx_credit;
        pending_flush(ctx);
    }
    battery_report_flush(ctx);
}

/* ------------------------------ USB 配置同步 ------------------------------ */

/**
  * @fn      usb_sync_arm
  * @brief   在 Dongle 模式已连接且允许自动同步时，预约从第 0 步开始同步 USB 配置。
  * @param   ctx: 链路上下文
  * @retval  None
  */
static void usb_sync_arm(link_context_t *ctx)
{
    if (ctx == NULL || !ctx->usb_auto_sync) {
        return;
    }
    if (ctx->device == NULL || ctx->device->mode != DEVICE_MODE_DONGLE ||
        ctx->device->link_state != LINK_STATE_CONNECTED) {
        return;
    }
    if (ctx->usb_sync_done || ctx->usb_sync_armed ||
        (ctx->usb_config_active && ctx->usb_config_internal)) {
        return;
    }
    ctx->usb_sync_step = 0u;
    ctx->usb_sync_armed = true;
}

/**
  * @fn      usb_sync_cancel
  * @brief   取消进行中的 USB 配置同步，并清除内部同步事务的状态。
  * @param   ctx: 链路上下文
  * @retval  None
  */
static void usb_sync_cancel(link_context_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    ctx->usb_sync_armed = false;
    ctx->usb_sync_step = 0u;
    ctx->usb_sync_done = false;
    if (ctx->usb_config_internal) {
        ctx->usb_config_active = false;
        ctx->usb_config_completed = false;
        ctx->usb_config_internal = false;
    }
}

/**
  * @fn      usb_sync_build_frame
  * @brief   按当前同步步骤（0=VID/PID，1=设备名，2=厂商名）构造要发给接收器的 V2 命令帧。
  * @param   ctx: 链路上下文
  * @param   frame: 输出命令帧
  * @retval  true: 构造成功；false: 长度非法或步骤越界
  */
static bool usb_sync_build_frame(link_context_t *ctx, protocol_v2_frame_t *frame)
{
    uint8_t cmd;
    uint8_t param_len;

    memset(frame, 0, sizeof(*frame));
    frame->type = PROTOCOL_V2_TYPE_COMMAND;
    frame->seq = ctx->usb_sync_seq++;
    switch (ctx->usb_sync_step) {
    case 0u:
        cmd = PROTOCOL_V2_CMD_SET_USB_IDS;
        frame->payload[2] = (uint8_t)(ctx->usb_cfg_vid & 0xFFu);
        frame->payload[3] = (uint8_t)((ctx->usb_cfg_vid >> 8) & 0xFFu);
        frame->payload[4] = (uint8_t)(ctx->usb_cfg_pid & 0xFFu);
        frame->payload[5] = (uint8_t)((ctx->usb_cfg_pid >> 8) & 0xFFu);
        param_len = 4u;
        break;
    case 1u:
        cmd = PROTOCOL_V2_CMD_SET_USB_NAME;
        if (ctx->usb_cfg_name_len == 0u ||
            ctx->usb_cfg_name_len > PROTOCOL_V2_USB_NAME_MAX) {
            return false;
        }
        memcpy(&frame->payload[2], ctx->usb_cfg_name, ctx->usb_cfg_name_len);
        param_len = ctx->usb_cfg_name_len;
        break;
    case 2u:
        cmd = PROTOCOL_V2_CMD_SET_USB_MANUFACTURER;
        if (ctx->usb_cfg_manufacturer_len == 0u ||
            ctx->usb_cfg_manufacturer_len > PROTOCOL_V2_USB_MANUFACTURER_MAX) {
            return false;
        }
        memcpy(&frame->payload[2], ctx->usb_cfg_manufacturer,
               ctx->usb_cfg_manufacturer_len);
        param_len = ctx->usb_cfg_manufacturer_len;
        break;
    default:
        return false;
    }
    frame->payload[0] = cmd;
    frame->payload[1] = param_len;
    frame->payload_len = (uint8_t)(2u + param_len);
    return true;
}

/**
  * @fn      link_controller_forward_usb_config
  * @brief   校验主控发来的 USB 配置命令（VID/PID、设备名、厂商名），先缓存到模组 Flash
  *          并启动向接收器的转发事务。
  * @param   ctx: 链路上下文
  * @param   frame: 收到的 V2 命令帧
  * @retval  true: 受理并持久化成功；false: 校验失败、状态不允许或落盘失败
  * @note    落盘失败时回滚内存中的旧配置，保证不出现半应用状态。
  */
bool link_controller_forward_usb_config(link_context_t *ctx,
                                        const protocol_v2_frame_t *frame)
{
    uint8_t i;
    uint8_t cmd;
    uint8_t param_len;
    uint16_t vid = 0u;
    uint16_t pid = 0u;
    bool visible = false;
    uint16_t old_vid;
    uint16_t old_pid;
    char old_name[PROTOCOL_V2_USB_NAME_MAX + 1u];
    uint8_t old_name_len;
    char old_manufacturer[PROTOCOL_V2_USB_MANUFACTURER_MAX + 1u];
    uint8_t old_manufacturer_len;
    uint32_t now_ms;

    if (ctx == NULL || frame == NULL || frame->payload_len < 2u ||
        ctx->usb_config_active || ctx->device->mode != DEVICE_MODE_DONGLE ||
        ctx->device->link_state != LINK_STATE_CONNECTED) {
        return false;
    }
    cmd = frame->payload[0];
    param_len = frame->payload[1];
    if (frame->payload_len != (uint8_t)(2u + param_len)) {
        return false;
    }
    if (cmd == PROTOCOL_V2_CMD_SET_USB_NAME ||
        cmd == PROTOCOL_V2_CMD_SET_USB_MANUFACTURER) {
        uint8_t max_len = (cmd == PROTOCOL_V2_CMD_SET_USB_NAME)
                        ? PROTOCOL_V2_USB_NAME_MAX
                        : PROTOCOL_V2_USB_MANUFACTURER_MAX;
        if (param_len == 0u || param_len > max_len) {
            return false;
        }
        for (i = 2u; i < frame->payload_len; ++i) {
            if (frame->payload[i] < 0x20u || frame->payload[i] > 0x7Eu) {
                return false;
            }
            if (frame->payload[i] != ' ') {
                visible = true;
            }
        }
        if (!visible) {
            return false;
        }
    } else if (cmd == PROTOCOL_V2_CMD_SET_USB_IDS) {
        if (param_len != 4u) {
            return false;
        }
        vid = (uint16_t)(frame->payload[2] |
                         ((uint16_t)frame->payload[3] << 8));
        pid = (uint16_t)(frame->payload[4] |
                         ((uint16_t)frame->payload[5] << 8));
        if (vid == 0u || pid == 0u) {
            return false;
        }
    } else {
        return false;
    }

    /* 先缓存到模组本地 Flash，接收器重新配对后可自动同步。 */
    old_vid = ctx->usb_cfg_vid;
    old_pid = ctx->usb_cfg_pid;
    old_name_len = ctx->usb_cfg_name_len;
    old_manufacturer_len = ctx->usb_cfg_manufacturer_len;
    memcpy(old_name, ctx->usb_cfg_name, sizeof(old_name));
    memcpy(old_manufacturer, ctx->usb_cfg_manufacturer, sizeof(old_manufacturer));
    if (cmd == PROTOCOL_V2_CMD_SET_USB_IDS) {
        ctx->usb_cfg_vid = vid;
        ctx->usb_cfg_pid = pid;
    } else if (cmd == PROTOCOL_V2_CMD_SET_USB_NAME) {
        memcpy(ctx->usb_cfg_name, &frame->payload[2], param_len);
        ctx->usb_cfg_name[param_len] = '\0';
        ctx->usb_cfg_name_len = param_len;
    } else {
        memcpy(ctx->usb_cfg_manufacturer, &frame->payload[2], param_len);
        ctx->usb_cfg_manufacturer[param_len] = '\0';
        ctx->usb_cfg_manufacturer_len = param_len;
    }
    if (!usb_cfg_persist(ctx)) {
        ctx->usb_cfg_vid = old_vid;
        ctx->usb_cfg_pid = old_pid;
        ctx->usb_cfg_name_len = old_name_len;
        ctx->usb_cfg_manufacturer_len = old_manufacturer_len;
        memcpy(ctx->usb_cfg_name, old_name, sizeof(old_name));
        memcpy(ctx->usb_cfg_manufacturer, old_manufacturer, sizeof(old_manufacturer));
        return false;
    }

    ctx->usb_config_frame = *frame;
    ctx->usb_config_active = true;
    ctx->usb_config_completed = false;
    ctx->usb_config_internal = false;
    ctx->usb_config_attempts = 0u;
    now_ms = ctx->hal->system->get_tick_ms();
    ctx->usb_config_start_ms = now_ms;
    ctx->usb_config_sent_ms = now_ms - 1500u;
    return true;
}

/**
  * @fn      link_controller_set_usb_auto_sync
  * @brief   打开或关闭配对后的 USB 配置自动同步开关，并持久化到 Flash。
  * @param   ctx: 链路上下文
  * @param   enabled: true: 开启自动同步；false: 关闭
  * @retval  true: 设置成功；false: 参数非法或持久化失败
  */
bool link_controller_set_usb_auto_sync(link_context_t *ctx, bool enabled)
{
    bool old;

    if (ctx == NULL) {
        return false;
    }
    old = ctx->usb_auto_sync;
    if (old == enabled) {
        if (enabled) {
            usb_sync_arm(ctx);
        }
        return true;
    }
    ctx->usb_auto_sync = enabled;
    if (!usb_cfg_persist(ctx)) {
        ctx->usb_auto_sync = old;
        return false;
    }
    if (enabled) {
        ctx->usb_sync_done = false;
        usb_sync_arm(ctx);
    } else {
        ctx->usb_sync_armed = false;
        ctx->usb_sync_step = 0u;
        if (ctx->usb_config_active && ctx->usb_config_internal) {
            ctx->usb_config_active = false;
            ctx->usb_config_completed = false;
            ctx->usb_config_internal = false;
        }
    }
    return true;
}

/**
  * @fn      link_controller_usb_config_ack
  * @brief   接收接收器返回的 USB 配置命令应答，匹配事务序号后记录结果。
  * @param   ctx: 链路上下文
  * @param   frame: 收到的应答帧
  * @retval  None
  */
void link_controller_usb_config_ack(link_context_t *ctx,
                                   const protocol_v2_frame_t *frame)
{
    if (ctx->usb_config_active && !ctx->usb_config_completed &&
        ctx->usb_config_attempts > 0u && frame->payload_len == 3u &&
        frame->payload[0] == PROTOCOL_V2_TYPE_COMMAND &&
        frame->payload[1] == ctx->usb_config_frame.seq) {
        ctx->usb_config_result = frame->payload[2];
        ctx->usb_config_completed = true;
    }
}

/**
  * @fn      usb_config_tick
  * @brief   驱动 USB 配置同步/转发事务：构造下一步命令、按 1500ms 周期重发、
  *          处理超时与重试上限，完成后推进内部同步步骤或上报结果事件。
  * @param   ctx: 链路上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  None
  */
static void usb_config_tick(link_context_t *ctx, uint32_t now_ms)
{
    uint8_t raw[PROTOCOL_V2_MAX_FRAME_SIZE];
    uint16_t len;
    protocol_v2_event_t event;

    if (ctx->usb_sync_armed && !ctx->usb_config_active) {
        if (!ctx->usb_auto_sync ||
            ctx->device->mode != DEVICE_MODE_DONGLE ||
            ctx->device->link_state != LINK_STATE_CONNECTED) {
            ctx->usb_sync_armed = false;
            ctx->usb_sync_step = 0u;
        } else {
            protocol_v2_frame_t frame;

            if (usb_sync_build_frame(ctx, &frame)) {
                ctx->usb_config_frame = frame;
                ctx->usb_config_active = true;
                ctx->usb_config_completed = false;
                ctx->usb_config_internal = true;
                ctx->usb_config_attempts = 0u;
                ctx->usb_config_result = PROTOCOL_V2_ERR_OK;
                ctx->usb_sync_armed = false;
                ctx->usb_config_start_ms = now_ms;
                ctx->usb_config_sent_ms = now_ms - 1500u;
            } else {
                ctx->usb_sync_armed = false;
                ctx->usb_sync_step = 0u;
                ctx->usb_sync_done = true;
            }
        }
    }
    if (!ctx->usb_config_active) {
        return;
    }
    if (!ctx->usb_config_completed &&
        (ctx->device->mode != DEVICE_MODE_DONGLE ||
         ctx->device->link_state != LINK_STATE_CONNECTED)) {
        ctx->usb_config_result = PROTOCOL_V2_ERR_LINK_UNAVAILABLE;
        ctx->usb_config_completed = true;
    }
    if (!ctx->usb_config_completed &&
        (uint32_t)(now_ms - ctx->usb_config_sent_ms) >= 1500u) {
        if (ctx->usb_config_attempts >= 3u) {
            ctx->usb_config_result = PROTOCOL_V2_ERR_ACK_TIMEOUT;
            ctx->usb_config_completed = true;
        } else {
            len = protocol_v2_encode(&ctx->usb_config_frame, raw, sizeof(raw));
            if (len > 0u && ctx->dongle != NULL &&
                ctx->dongle->send_report != NULL &&
                ctx->dongle->send_report(raw, len)) {
                ++ctx->usb_config_attempts;
                ctx->usb_config_sent_ms = now_ms;
            } else if ((uint32_t)(now_ms - ctx->usb_config_start_ms) >= 5000u) {
                ctx->usb_config_result = PROTOCOL_V2_ERR_BUSY;
                ctx->usb_config_completed = true;
            } else {
                ctx->usb_config_sent_ms = now_ms;
            }
        }
    }
    if (ctx->usb_config_completed) {
        if (ctx->usb_config_internal) {
            uint8_t step = ctx->usb_sync_step;
            uint8_t result = ctx->usb_config_result;

            ctx->usb_config_active = false;
            ctx->usb_config_completed = false;
            ctx->usb_config_internal = false;
            (void)result;
            RF_V2_DBG_I("[RF][LINK] usb auto sync step=%d result=%d\r\n",
                        (int)step, (int)result);
            if (step < 2u && ctx->usb_auto_sync &&
                ctx->device->mode == DEVICE_MODE_DONGLE &&
                ctx->device->link_state == LINK_STATE_CONNECTED) {
                ctx->usb_sync_step = (uint8_t)(step + 1u);
                ctx->usb_sync_armed = true;
            } else {
                ctx->usb_sync_step = 0u;
                ctx->usb_sync_done = true;
            }
        } else {
            memset(&event, 0, sizeof(event));
            event.event_id = PROTOCOL_V2_EVT_USB_CONFIG_RESULT;
            event.param_len = 3u;
            event.params[0] = ctx->usb_config_frame.payload[0];
            event.params[1] = ctx->usb_config_frame.seq;
            event.params[2] = ctx->usb_config_result;
            if (uart_link_send_event(&app_get_context()->uart_link, &event)) {
                ctx->usb_config_active = false;
                ctx->usb_config_completed = false;
            }
        }
    }
}

/*
 * BLE 广播监督器。
 *
 * 深睡唤醒、异常断链之后，链路最怕的是「以为自己在广播，其实空中什么都没有」，
 * 或者「一直在对着一台没在扫描的主机做定向广播」。
 * 这里用三个时间点兜住这两种情况：
 *   1) 唤醒后延迟一小会儿再开广播（等协议栈时钟恢复）；
 *   2) 定向窗口内没人应答就换成带名称的普通广播；
 *   3) 广播请求被拒绝时每 500ms 重试一次。
 * DONGLE 侧有自己的扫描/定向重试节拍，不受这里影响。
 */
/**
  * @fn      adv_supervisor
  * @brief   BLE 广播监督器：负责唤醒后的延迟开播、定向广播超时转普通广播、
  *          以及广播意外停止后的周期性重试。
  * @param   ctx: 链路上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  None
  * @note    仅作用于 BLE 模式；Dongle 侧有自己的重试节拍。
  */
static void adv_supervisor(link_context_t *ctx, uint32_t now_ms)
{
    if (ctx->device->mode != DEVICE_MODE_BLE || ctx->device->is_offline ||
        ctx->rf_test_active || ctx->rf_test_reset_pending ||
        ctx->device->link_state == LINK_STATE_CONNECTED ||
        ctx->device->link_state == LINK_STATE_OFFLINE) {
        return;
    }

    if (ctx->adv_start_pending) {
        if ((int32_t)(now_ms - ctx->adv_start_at_ms) < 0) {
            return;
        }
        ctx->adv_start_pending = false;
        ctx->last_adv_retry_ms = now_ms;
        (void)link_controller_start_advertising(ctx);
        return;
    }

    if (ctx->device->link_intent == LINK_INTENT_NONE) {
        return;
    }

    if (!ctx->adv_undirect && ctx->adv_undirect_at_ms != 0u &&
        (int32_t)(now_ms - ctx->adv_undirect_at_ms) >= 0) {
        /*
         * 定向广播没人应答：改用普通广播，让主控的扫描直接看到我们。
         * 必须先停掉正在跑的那条定向广播：协议栈不接受「广播进行中重设参数」，
         * 否则这一步会被静默丢弃，设备就一直挂在指向错误对端的定向广播上，
         * 主控既扫不到也连不上（切入 DONGLE 再切回 BLE 时最容易踩到）。
         */
        if (ctx->ble != NULL && ctx->ble->stop_advertising != NULL) {
            (void)ctx->ble->stop_advertising();
        }
        ctx->adv_undirect = true;
        ctx->adv_undirect_at_ms = 0u;
        ctx->last_adv_retry_ms = now_ms;
        RF_V2_DBG_I("[RF][LINK] direct adv timeout -> undirected\r\n");
        (void)link_controller_start_advertising(ctx);
        return;
    }

    if (ctx->device->link_state != LINK_STATE_ADVERTISING &&
        (uint32_t)(now_ms - ctx->last_adv_retry_ms) >= LINK_ADV_RETRY_MS) {
        ctx->last_adv_retry_ms = now_ms;
        (void)link_controller_start_advertising(ctx);
    }
}

/* ------------------------------ 主循环节拍 ------------------------------ */

/**
  * @fn      link_controller_tick
  * @brief   链路控制器周期任务：处理出厂复位、射频测试超时与延迟复位、
  *          USB 配置同步、配置落盘、报告/电量冲刷、广播监督、连接参数更新与系统复位。
  * @param   ctx: 链路上下文
  * @param   now_ms: 当前系统毫秒计时
  * @retval  None
  */
void link_controller_tick(link_context_t *ctx, uint32_t now_ms)
{
    if (ctx == NULL || !ctx->is_initialized) {
        return;
    }
    if (ctx->factory_reset_pending) {
        if (!uart_link_is_busy(&app_get_context()->uart_link)) {
            ctx->factory_reset_pending = false;
            diag_tag(ctx, 9u);
            (void)link_controller_stop_advertising(ctx);
            (void)link_controller_disconnect(ctx);
            ctx->device->link_state = LINK_STATE_OFFLINE;
            if (ctx->ble != NULL && ctx->ble->delete_all_bonds != NULL) {
                (void)ctx->ble->delete_all_bonds();
            }
            if (ctx->dongle != NULL && ctx->dongle->clear_bond_info != NULL) {
                (void)ctx->dongle->clear_bond_info();
            }
            if (!bond_store_factory_reset()) {
                RF_V2_DBG_W("[RF][LINK] factory reset flash erase failed\r\n");
            }
            ctx->need_save_config = false;
            ctx->save_fail_count = 0u;
            ctx->rf_test_active = false;
            ctx->rf_test_reset_pending = false;
            ctx->need_reset = true;
        }
        return;
    }
    if (ctx->rf_test_active) {
        if ((int32_t)(now_ms - ctx->rf_test_deadline_ms) >= 0) {
            rf_test_finish(ctx, now_ms);
        }
        return;
    }
    if (ctx->rf_test_reset_pending) {
        if ((int32_t)(now_ms - ctx->rf_test_reset_at_ms) >= 0 &&
            !uart_link_is_busy(&app_get_context()->uart_link) &&
            ctx->hal != NULL && ctx->hal->system != NULL &&
            ctx->hal->system->reset != NULL) {
            ctx->rf_test_reset_pending = false;
            ctx->hal->system->reset(0u);
        }
        return;
    }

    usb_config_tick(ctx, now_ms);
    save_config(ctx);
    pending_flush(ctx);
    battery_report_flush(ctx);
    adv_supervisor(ctx, now_ms);

    /* 加密后延迟 3 秒再发连接参数更新请求。 */
    if (ctx->conn_param_update_at_ms != 0u) {
        if (ctx->conn_param_update_at_ms == 1u) {
            ctx->conn_param_update_at_ms = now_ms;
        } else if ((uint32_t)(now_ms - ctx->conn_param_update_at_ms) >=
                   LINK_CONN_PARAM_UPDATE_DELAY_MS) {
            ctx->conn_param_update_at_ms = 0u;
            if (ctx->device->mode == DEVICE_MODE_BLE && ctx->ble != NULL &&
                ctx->ble->update_connection_params != NULL) {
                (void)ctx->ble->update_connection_params(
                    ctx->active_conidx, LINK_CONN_INTERVAL,
                    LINK_CONN_LATENCY, LINK_CONN_TIMEOUT);
            }
        }
    }

        /*
     * 复位绝不能抢在一次待保存的配置前面：
     * 模式／通道／bond 的变更必须先落盘，
     * 否则这次切换在重启之后就丢了。
     * save_config() 在成功时、或者在有界重试预算耗尽之后，
     * 都会清掉 need_save_config。
     */
    if (ctx->need_reset &&
        ctx->hal != NULL && ctx->hal->system != NULL &&
        ctx->hal->system->reset != NULL) {
        /*
         * 复位要先把「预告」打出去，不能一拿到空闲就重启：
         * 复位前后串口会黑一段，主控若正好在这时发命令，帧就凭空消失
         * （收到 ACK 的下一条命令却永远没有回应）。
         * 预告期内 handle_command 只放行 RESET，其余回 LINK_UNAVAILABLE 让主控重试。
         */
        if (!ctx->reset_announced) {
            ctx->reset_announced = true;
            ctx->reset_at_ms = now_ms + LINK_RESET_NOTICE_MS;
        } else if ((int32_t)(now_ms - ctx->reset_at_ms) >= 0 &&
                   !ctx->need_save_config &&
                   !uart_link_is_busy(&app_get_context()->uart_link)) {
            ctx->need_reset = false;
            ctx->reset_announced = false;
            ctx->hal->system->reset(0u);
        }
    }
}
