#include "app_context.h"

#include <string.h>

#include "platform_context.h"
#include "platform_compat.h"
#include "link_controller.h"
#include "power_context.h"
#include "uart_context.h"
#include "bond_store.h"
#include "pin_config.h"
#include "common_types.h"
#include "protocol_v2.h"
#include "boot_common.h"
#include "v2_debug.h"

#include "ble_stack.h"
#include "gap_api.h"
#include "plf.h"

/*
 * 组装根。持有唯一的静态 system_context_t，把所有依赖接起来，
 * 然后跑主循环。没有任何其它模块会创建单例。
 */

#define APP_STATUS_PUBLISH_INTERVAL_MS 200u

extern void platform_hal_init(hal_context_t *hal);
extern const link_ble_backend_t platform_ble_backend;
extern const link_dongle_backend_t platform_dongle_backend;

/* 固件里唯一的全局上下文（只给 SDK 回调做桥接用）。 */
static system_context_t s_system;
static bool s_stack_sleep_disabled = true;
static bool s_enter_boot_pending;
static uint32_t s_enter_boot_at_ms;
static bool s_deep_sleep_pending;
static uint32_t s_deep_sleep_at_ms;
/* 深睡唤醒后 flash 命令通道失效，必须整机复位回干净状态（见 proj_main 说明）。 */
static bool s_wake_reboot_pending;
static uint32_t s_wake_reboot_at_ms;
static bool s_host_power_valid;
static uint8_t s_host_power_state;
static bool s_host_power_pending;

void app_on_host_power(uint8_t state)
{
    state = (uint8_t)(state != 0u ? 1u : 0u);
    if (!s_host_power_valid || s_host_power_state != state) {
        s_host_power_valid = true;
        s_host_power_state = state;
        s_host_power_pending = true;
    }
}

system_context_t *app_get_context(void)
{
    return &s_system;
}

static void publish_status(system_context_t *ctx);

extern void dis_set_pnp_id(uint16_t vid, uint16_t pid);
extern void dis_set_manufacturer_name(const char *name, uint8_t length);
extern void dis_set_model_name(const char *name, uint8_t length);

static bool text_is_visible(const uint8_t *text, uint8_t length)
{
    uint8_t i;
    bool visible = false;

    for (i = 0u; i < length; ++i) {
        if (text[i] < 0x20u || text[i] > 0x7Eu) {
            return false;
        }
        if (text[i] != (uint8_t)' ') {
            visible = true;
        }
    }
    return visible;
}

/* 运行期修改 DIS 制造商名称 / 型号（产品）名称；写 Flash 后再立即应用。 */
static bool handle_ble_identity_command(const protocol_v2_frame_t *frame)
{
    char manufacturer[BOND_STORE_BLE_MANUFACTURER_MAX + 1u];
    char product[BOND_STORE_BLE_PRODUCT_MAX + 1u];
    uint8_t manufacturer_len = (uint8_t)(sizeof(BOND_STORE_BLE_MANUFACTURER_DEFAULT) - 1u);
    uint8_t product_len = (uint8_t)(sizeof(BOND_STORE_BLE_PRODUCT_DEFAULT) - 1u);
    uint8_t param_len;
    const uint8_t *params;

    if (frame == NULL) {
        return false;
    }
    param_len = frame->payload[1];
    params = &frame->payload[2];
    memcpy(manufacturer, BOND_STORE_BLE_MANUFACTURER_DEFAULT, manufacturer_len);
    memcpy(product, BOND_STORE_BLE_PRODUCT_DEFAULT, product_len);
    (void)bond_store_load_ble_identity(manufacturer, &manufacturer_len,
                                       product, &product_len);
    if (frame->payload[0] == PROTOCOL_V2_CMD_SET_BLE_MANUFACTURER) {
        if (param_len == 0u) {
            manufacturer_len = (uint8_t)(sizeof(BOND_STORE_BLE_MANUFACTURER_DEFAULT) - 1u);
            memcpy(manufacturer, BOND_STORE_BLE_MANUFACTURER_DEFAULT, manufacturer_len);
        } else {
            if (!text_is_visible(params, param_len)) {
                return false;
            }
            memcpy(manufacturer, params, param_len);
            manufacturer_len = param_len;
        }
    } else {
        if (param_len == 0u) {
            product_len = (uint8_t)(sizeof(BOND_STORE_BLE_PRODUCT_DEFAULT) - 1u);
            memcpy(product, BOND_STORE_BLE_PRODUCT_DEFAULT, product_len);
        } else {
            if (!text_is_visible(params, param_len)) {
                return false;
            }
            memcpy(product, params, param_len);
            product_len = param_len;
        }
    }
    manufacturer[manufacturer_len] = '\0';
    product[product_len] = '\0';
    if (!bond_store_save_ble_identity(manufacturer, manufacturer_len,
                                      product, product_len)) {
        return false;
    }
    dis_set_manufacturer_name(manufacturer, manufacturer_len);
    dis_set_model_name(product, product_len);
    RF_V2_DBG_I("[RF][APP] DIS identity manufacturer='%s' product='%s'\r\n",
                manufacturer, product);
    return true;
}

/* APP 编译日期时间，来自编译器内置 __DATE__("Mmm dd yyyy") 与 __TIME__("HH:MM:SS")。 */
static const char s_build_date_time[] = __DATE__ " " __TIME__;

static void build_time_payload(uint8_t payload[8])
{
    static const char month_names[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    uint16_t year = (uint16_t)(((s_build_date_time[7] - '0') * 1000) +
                               ((s_build_date_time[8] - '0') * 100) +
                               ((s_build_date_time[9] - '0') * 10) +
                               (s_build_date_time[10] - '0'));
    uint8_t month = 1u;
    uint8_t i;

    for (i = 0u; i < 12u; ++i) {
        if (memcmp(&s_build_date_time[0], &month_names[i * 3u], 3u) == 0) {
            month = (uint8_t)(i + 1u);
            break;
        }
    }
    payload[0] = (uint8_t)(year & 0xFFu);
    payload[1] = (uint8_t)(year >> 8);
    payload[2] = month;
    payload[3] = (uint8_t)((((s_build_date_time[4] == ' ')
                                ? 0u : (uint8_t)(s_build_date_time[4] - '0')) * 10u) +
                           (uint8_t)(s_build_date_time[5] - '0'));
    payload[4] = (uint8_t)(((s_build_date_time[12] - '0') * 10) +
                           (s_build_date_time[13] - '0'));
    payload[5] = (uint8_t)(((s_build_date_time[15] - '0') * 10) +
                           (s_build_date_time[16] - '0'));
    payload[6] = (uint8_t)(((s_build_date_time[18] - '0') * 10) +
                           (s_build_date_time[19] - '0'));
    payload[7] = 0u;
}

/* 运行期修改模组 BLE HID 的 DIS PnP VID/PID；先落盘校验，再立即应用到 GATT。 */
static bool handle_ble_ids_command(system_context_t *ctx,
                                   const protocol_v2_frame_t *frame)
{
    uint16_t vid;
    uint16_t pid;

    (void)ctx;
    if (frame == NULL || frame->payload_len != 6u ||
        frame->payload[0] != PROTOCOL_V2_CMD_SET_BLE_IDS ||
        frame->payload[1] != 4u) {
        return false;
    }
    vid = (uint16_t)(frame->payload[2] | ((uint16_t)frame->payload[3] << 8));
    pid = (uint16_t)(frame->payload[4] | ((uint16_t)frame->payload[5] << 8));
    if (vid == 0u || pid == 0u) {
        return false;
    }
    if (!bond_store_save_ble_ids(vid, pid)) {
        return false;
    }
    dis_set_pnp_id(vid, pid);
    return true;
}

/* 外部输入模式应用主控电量；自主采样模式禁止覆盖。 */
static bool handle_battery_status_command(system_context_t *ctx,
                                          const protocol_v2_frame_t *frame)
{
    uint8_t percent;
    uint8_t battery_state;

    if (ctx == NULL || frame == NULL || frame->payload_len != 4u) {
        return false;
    }
    if (frame->payload[0] != PROTOCOL_V2_CMD_SET_BATTERY_STATUS ||
        frame->payload[1] != 2u) {
        return false;
    }
    percent = frame->payload[2];
    battery_state = frame->payload[3];
    RF_V2_DBG_I("[RF][APP] SET_BATTERY_STATUS percent=%d state=0x%02X seq=%d\r\n",
                (int)percent, (unsigned int)battery_state, (int)frame->seq);
    if (!power_manager_apply_host_status(&ctx->power, percent, battery_state)) {
        RF_V2_DBG_W("[RF][APP] SET_BATTERY_STATUS rejected percent=%d state=%d\r\n",
                    (int)percent, (int)battery_state);
        return false;
    }
    (void)link_controller_report_battery(&ctx->link, percent);
    publish_status(ctx);
    return true;
}

/*
 * 板级配置命令。它们走同一条链路，但和无线状态机毫无关系，
 * 所以放在这里处理而不是丢给 link_controller：
 * 配置属于产品，不属于链路。
 *
 * 成功 ACK 确认业务受理；配置的持久化和无线送达仍需单独确认。
 * 主控通过 STATUS.profile_tag 或 GET_PIN_STATE 确认实际配置。
 */
static bool handle_pin_config_command(system_context_t *ctx,
                                      const protocol_v2_frame_t *frame)
{
    const uint8_t *params;
    uint8_t param_len;

    if (ctx == NULL || protocol_v2_validate_command(frame) != PROTOCOL_V2_ERR_OK) {
        return false;
    }
    param_len = frame->payload[1];
    params = &frame->payload[2];

    switch ((protocol_v2_command_id_t)frame->payload[0]) {
    case PROTOCOL_V2_CMD_SET_PIN_CONFIG:
        if ((uint16_t)(2u + param_len) != (uint16_t)frame->payload_len ||
            param_len == 0u || (param_len % PIN_MAP_ENTRY_BYTES) != 0u) {
            RF_V2_DBG_W("[RF][APP] SET_PIN_CONFIG bad param_len=%d payload=%d\r\n",
                        (int)param_len, (int)frame->payload_len);
            return false; /* 格式或业务失败必须明确拒绝。 */
        }
        if (ctx->power.source == 1u) {
            uint8_t i;
            for (i = 0u; i < param_len; i += PIN_MAP_ENTRY_BYTES) {
                if (params[i] == PIN_MAP_ID(3u, 0u)) {
                    return false; /* 自采样占用PD0，禁止GPIO命令改掉ADC复用。 */
                }
            }
        }
        if (!pin_config_set_table(params, (uint8_t)(param_len / PIN_MAP_ENTRY_BYTES))) {
            RF_V2_DBG_W("[RF][APP] SET_PIN_CONFIG rejected at entry %d\r\n",
                        (int)pin_config_last_error());
            return false;
        }
        RF_V2_DBG_I("[RF][APP] SET_PIN_CONFIG applied %d entries (RAM only)\r\n",
                    (int)(param_len / PIN_MAP_ENTRY_BYTES));
        break;

    case PROTOCOL_V2_CMD_COMMIT_PIN_CONFIG:
                /*
         * 持久化当前已生效的那张表。
         * 如果上一条 SET 被拒了，这里存的就是上一张表 ——
         * 所以才必须「先验证，再 COMMIT」。
         */
        if (!pin_config_commit()) {
            return false;
        }
        break;

    case PROTOCOL_V2_CMD_RESET_PIN_CONFIG:
        if (!pin_config_reset_defaults()) {
            return false;
        }
        break;

    case PROTOCOL_V2_CMD_GET_PIN_STATE: {
        uint32_t levels = 0u;
        uint32_t valid = 0u;

        pin_config_snapshot(&levels, &valid);
        RF_V2_DBG_I("[RF][APP] GET_PIN_STATE levels=0x%X valid=0x%X\r\n",
                    (unsigned int)levels, (unsigned int)valid);
        return uart_link_send_gpio_state(&ctx->uart_link, levels, valid);
    }

    default:
        return false;
    }

        /*
     * 立刻反映新电平，不必等 200ms 那一拍；
     * publish_status() 只在有变化时才打印。
     */
    publish_status(ctx);
    return true;
}

static bool process_event_accepted(system_context_t *ctx, const app_event_t *event);

static void uart_event_cb(void *owner_ctx, const app_event_t *event, void *user_data)
{
    bool accepted = process_event_accepted((system_context_t *)owner_ctx, event);

    if (user_data != NULL) {
        protocol_v2_error_t *result = (protocol_v2_error_t *)user_data;
        /* 报告拥塞可原序号重试；命令业务 false 用现有错误码明确拒绝。 */
        *result = accepted ? PROTOCOL_V2_ERR_OK :
            ((event->id == APP_EVENT_HID_REPORT_RECEIVED ||
              event->id == APP_EVENT_RAW_REPORT_RECEIVED) ? PROTOCOL_V2_ERR_BUSY :
                                                         PROTOCOL_V2_ERR_LINK_UNAVAILABLE);
    }
}

void app_publish_event(system_context_t *ctx, const app_event_t *event)
{
    app_process_event(ctx, event);
}

void app_process_event(system_context_t *ctx, const app_event_t *event)
{
    (void)process_event_accepted(ctx, event);
}

static bool process_event_accepted(system_context_t *ctx, const app_event_t *event)
{
    const protocol_v2_frame_t *frame;

    if (ctx == NULL || event == NULL) {
        return false;
    }
    frame = (const protocol_v2_frame_t *)event->payload;

    switch (event->id) {
    case APP_EVENT_COMMAND_RECEIVED:
        if (protocol_v2_validate_command(frame) != PROTOCOL_V2_ERR_OK) {
            return false;
        }
        /* 按命令号分流，专用处理失败不能落入默认分支被当成成功。 */
        switch ((protocol_v2_command_id_t)frame->payload[0]) {
        case PROTOCOL_V2_CMD_ENTER_BOOT:
            if (fr_boot_request() != BRIDGE_OK) {
                return false;
            }
            s_enter_boot_pending = true;
            s_enter_boot_at_ms = ctx->hal.system->get_tick_ms();
            return true;
        case PROTOCOL_V2_CMD_DEEP_SLEEP:
            if (ctx->device.mode == DEVICE_MODE_USB ||
                ctx->link.rf_test_active || ctx->link.rf_test_reset_pending ||
                !link_controller_enter_deep_sleep(&ctx->link)) {
                return false;
            }
            s_deep_sleep_pending = true;
            s_deep_sleep_at_ms = ctx->hal.system->get_tick_ms();
            return true;
        case PROTOCOL_V2_CMD_GET_STATUS:
            publish_status(ctx);
            return true;
        case PROTOCOL_V2_CMD_SET_USB_NAME:
        case PROTOCOL_V2_CMD_SET_USB_IDS:
        case PROTOCOL_V2_CMD_SET_USB_MANUFACTURER:
            return link_controller_forward_usb_config(&ctx->link, frame);
        case PROTOCOL_V2_CMD_SET_USB_AUTO_SYNC:
            return link_controller_set_usb_auto_sync(&ctx->link,
                                                     frame->payload[2] != 0u);
        case PROTOCOL_V2_CMD_SET_BLE_IDS:
            return handle_ble_ids_command(ctx, frame);
        case PROTOCOL_V2_CMD_SET_BLE_MANUFACTURER:
        case PROTOCOL_V2_CMD_SET_BLE_PRODUCT_NAME:
            return handle_ble_identity_command(frame);
        case PROTOCOL_V2_CMD_SET_BATTERY_STATUS:
            return handle_battery_status_command(ctx, frame);
        case PROTOCOL_V2_CMD_CONFIG_BATTERY_SAMPLE:
            return power_manager_config_sample(&ctx->power,
                (uint16_t)(frame->payload[2] | ((uint16_t)frame->payload[3] << 8)),
                (uint16_t)(frame->payload[4] | ((uint16_t)frame->payload[5] << 8)));
        case PROTOCOL_V2_CMD_SET_BATTERY_SOURCE:
            if (frame->payload[2] == 1u) {
                uint32_t levels;
                uint32_t valid;
                pin_config_snapshot(&levels, &valid);
                if ((valid & (1uL << PIN_MAP_ID(3u, 0u))) != 0u) {
                    return false; /* 先移除PD0的普通GPIO配置，再开启ADC。 */
                }
            }
            if (!power_manager_set_source(&ctx->power, frame->payload[2])) {
                return false;
            }
            ctx->link.battery_report_pending = false;
            publish_status(ctx);
            return true;
        case PROTOCOL_V2_CMD_GET_BATTERY_VOLTAGE: {
            uint8_t payload[12];

            power_manager_voltage_payload(&ctx->power, payload);
            return uart_link_send_battery_voltage(&ctx->uart_link, payload);
        }
        case PROTOCOL_V2_CMD_GET_BUILD_TIME: {
            uint8_t payload[8];

            build_time_payload(payload);
            return uart_link_send_build_time(&ctx->uart_link, payload);
        }
        case PROTOCOL_V2_CMD_SET_PIN_CONFIG:
        case PROTOCOL_V2_CMD_COMMIT_PIN_CONFIG:
        case PROTOCOL_V2_CMD_RESET_PIN_CONFIG:
        case PROTOCOL_V2_CMD_GET_PIN_STATE:
            return handle_pin_config_command(ctx, frame);
        default:
            return link_controller_handle_command(&ctx->link, frame);
        }

    case APP_EVENT_HID_REPORT_RECEIVED:
        if (frame != NULL && frame->payload_len >= 3u) {
            uint8_t report_id = frame->payload[0];
            uint8_t flags = frame->payload[1];
            uint8_t length = frame->payload[2];
            if (flags != 0u || length > (PROTOCOL_V2_MAX_PAYLOAD - 3u) ||
                (uint16_t)frame->payload_len != (uint16_t)(3u + length)) {
                return false;
            }
            if (link_controller_send_hid_report(&ctx->link, report_id,
                                                &frame->payload[3], length)) {
                return true;
            }
            RF_V2_DBG_W("[RF][APP] HID rejected rid=%d len=%d\r\n", (int)report_id, (int)length);
        }
        return false;

    case APP_EVENT_RAW_REPORT_RECEIVED:
        if (frame != NULL && frame->payload_len == PROTOCOL_V2_RAW_SIZE) {
            if (link_controller_send_hid_report(&ctx->link, 6u,
                                                frame->payload, PROTOCOL_V2_RAW_SIZE)) {
                return true;
            }
            RF_V2_DBG_W("[RF][APP] Raw queue rejected\r\n");
        }
        return false;

    case APP_EVENT_BATTERY_UPDATED:
        (void)link_controller_report_battery(&ctx->link, ctx->device.battery_percent);
        publish_status(ctx);
        return true;

    case APP_EVENT_BATTERY_STATUS_CHANGED:
        publish_status(ctx);
        return true;

    case APP_EVENT_HID_OUTPUT_RECEIVED:
        if (frame != NULL && frame->payload_len >= 1u) {
            device_state_set_led_mask(&ctx->device, frame->payload[0]);
            publish_status(ctx);
            return true;
        }
        return false;

    default:
        return false;
    }
}

/*
 * STATUS 每 200ms 上报一次；每帧都全量打印会把控制台刷爆。
 * 所以 INFO 那一行只在主控真正关心的字段发生变化时才打，
 * 逐帧细节留在 TRACE 级。
 */
static uint8_t s_status_snapshot[8];
static bool s_status_snapshot_valid;

typedef struct {
    bool valid;
    uint8_t mode;
    uint8_t channel;
    uint8_t link_state;
    uint8_t charge_bits;
    bool low_notified;
    bool low_pending;
} state_event_snapshot_t;

static state_event_snapshot_t s_state_events;

/* 链路/充电/低电状态变化主动上报；发送失败时下一拍重试。 */
static void app_emit_state_events(system_context_t *ctx)
{
    protocol_v2_event_t event;
    uint8_t mode = (uint8_t)ctx->device.mode;
    uint8_t channel = ctx->device.channel;
    uint8_t link_state = (uint8_t)ctx->device.link_state;
    uint8_t charge_bits = (uint8_t)(ctx->device.battery_state &
                                    (PROTOCOL_V2_BATTERY_STATE_CHARGING |
                                     PROTOCOL_V2_BATTERY_STATE_FULL));
    bool low = (ctx->device.battery_state & PROTOCOL_V2_BATTERY_STATE_LOW) != 0u;

    memset(&event, 0, sizeof(event));
    if (!s_state_events.valid) {
        s_state_events.valid = true;
        s_state_events.mode = mode;
        s_state_events.channel = channel;
        s_state_events.link_state = link_state;
        s_state_events.charge_bits = charge_bits;
        s_state_events.low_notified = low;
        s_state_events.low_pending = false;
        event.event_id = PROTOCOL_V2_EVT_LINK_STATE_CHANGED;
        event.param_len = 3u;
        event.params[0] = mode;
        event.params[1] = channel;
        event.params[2] = link_state;
        (void)uart_link_send_event(&ctx->uart_link, &event);
        return;
    }

    if (mode != s_state_events.mode || channel != s_state_events.channel ||
        link_state != s_state_events.link_state) {
        event.event_id = PROTOCOL_V2_EVT_LINK_STATE_CHANGED;
        event.param_len = 3u;
        event.params[0] = mode;
        event.params[1] = channel;
        event.params[2] = link_state;
        if (uart_link_send_event(&ctx->uart_link, &event)) {
            s_state_events.mode = mode;
            s_state_events.channel = channel;
            s_state_events.link_state = link_state;
        }
    }

    if (charge_bits != s_state_events.charge_bits) {
        event.event_id = PROTOCOL_V2_EVT_CHARGE_CHANGED;
        event.param_len = 1u;
        event.params[0] = ctx->device.battery_state;
        if (uart_link_send_event(&ctx->uart_link, &event)) {
            s_state_events.charge_bits = charge_bits;
        }
    }

    if (!low) {
        s_state_events.low_pending = false;
        s_state_events.low_notified = false;
    } else if (!s_state_events.low_notified) {
        s_state_events.low_pending = true;
    }
    if (s_state_events.low_pending) {
        event.event_id = PROTOCOL_V2_EVT_BATTERY_LOW;
        event.param_len = 2u;
        event.params[0] = ctx->device.battery_percent;
        event.params[1] = ctx->device.battery_state;
        if (uart_link_send_event(&ctx->uart_link, &event)) {
            s_state_events.low_pending = false;
            s_state_events.low_notified = true;
        }
    }

    if (s_host_power_pending) {
        event.event_id = PROTOCOL_V2_EVT_HOST_POWER_CHANGED;
        event.param_len = 1u;
        event.params[0] = s_host_power_state;
        if (uart_link_send_event(&ctx->uart_link, &event)) {
            s_host_power_pending = false;
        }
    }
}

static void publish_status(system_context_t *ctx)
{
    protocol_v2_status_t status;
    protocol_v2_frame_t frame;

    memset(&status, 0, sizeof(status));
    status.mode = (uint8_t)ctx->device.mode;
    status.channel = ctx->device.channel;
    status.link_state = (uint8_t)ctx->device.link_state;
    status.led_mask = ctx->device.led_mask;
    status.battery_percent = ctx->device.battery_percent;
    status.battery_state = ctx->device.battery_state;
    status.link_intent = (uint8_t)ctx->device.link_intent;
    status.profile_tag = pin_config_profile_tag();

    (void)protocol_v2_build_status(0u, &status, &frame);
    if (!s_status_snapshot_valid || memcmp(s_status_snapshot, frame.payload, 8u) != 0) {
        memcpy(s_status_snapshot, frame.payload, 8u);
        s_status_snapshot_valid = true;
        RF_V2_DBG_I("[RF][APP] STATUS mode=%d ch=%d link=%d intent=%d "
                    "led=0x%02X pct=%d state=0x%02X profile=0x%02X\r\n",
                    (int)status.mode, (int)status.channel, (int)status.link_state,
                    (int)status.link_intent, (unsigned int)status.led_mask,
                    (int)status.battery_percent, (unsigned int)status.battery_state,
                    (unsigned int)status.profile_tag);
    }
    (void)uart_link_send_status(&ctx->uart_link, &status);
}

void app_init(system_context_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    memset(&s_state_events, 0, sizeof(s_state_events));

    platform_hal_init(&ctx->hal);

    /* GPIO 仅用于主控声明的板级配置。 */
    if (ctx->hal.gpio != NULL && ctx->hal.gpio->init != NULL) {
        (void)ctx->hal.gpio->init();
    }

        /*
     * flash 必须在读回板级配置之前就绑定好 ——
     * bond_store 在没有 flash 操作时会静默地报「没有记录」，
     * 结果是每次开机都悄悄回落到编译期默认表。
     */
    bond_store_init(ctx->hal.flash);

    pin_config_init(ctx->hal.gpio);

    device_state_init(&ctx->device);
    platform_adapter_bind(ctx);
    platform_adapter_init();

    link_context_init(&ctx->link, &ctx->device, &ctx->hal,
                      &platform_ble_backend, &platform_dongle_backend);
    power_context_init(&ctx->power, &ctx->hal, &ctx->device, uart_event_cb, ctx);
    power_manager_restore(&ctx->power);
    uart_link_context_init(&ctx->uart_link, &ctx->hal, uart_event_cb, ctx);

        /*
     * 在注册任何 GATT 服务之前，先把根上下文标成可用。
     * 只要 is_initialized 还是 false，GAP 适配层就会丢掉每一个事件，
     * 而 GAP_EVT_ALL_SVC_ADDED 可能在这个函数还没跑完时就到达 ——
     * 把它丢掉，设备就会自称「正在广播」，空中却什么都没有。
     * GAP 事件会碰到的所有东西（链路控制器）都已在上面接好。
     */
    ctx->is_initialized = true;

        /*
     * 要在选择 GATT 服务集之前先恢复持久化的模式：
     * 设备名、appearance 和安全设置在不同模式之间都不一样，
     * 顺序搞反的话注册的就是默认模式的服务，
     * 而链路控制器之后却按 flash 里存的那个模式跑。
     */
    (void)link_controller_load_config(&ctx->link);

        /*
     * 在链路控制器开始广播之前，按恢复出来的模式注册 GATT 服务／安全设置
     * （GAP_EVT_ALL_SVC_ADDED 就是在这里到达的）。
     */
    if (ctx->device.mode == DEVICE_MODE_DONGLE) {
        gap_dev_name_set((uint8_t *)"FR_DONGLE__MOS", strlen("FR_DONGLE__MOS"));
        if (ctx->link.dongle != NULL && ctx->link.dongle->init != NULL) {
            (void)ctx->link.dongle->init();
        }
    } else if (ctx->device.mode == DEVICE_MODE_BLE) {
                /*
         * 名称不在这里设置：它是主控可配的（SET_BLE_NAME）并存在 flash 里，
         * 所以归 BLE 后端所有 —— 它拼出 "<产品名>-BT<n>"，
         * 并把同一个字符串同时推进 GAP 服务和广播载荷。
         * 当初在这里硬编码，才导致扫描列表显示「KB-G9750-BT2」
         * 而 GATT 里却是「3Think Gaming Keyboard」。
         */
        gap_set_dev_appearance(GAP_APPEARE_HID_KEYBOARD);
        if (ctx->link.ble != NULL && ctx->link.ble->init != NULL) {
            (void)ctx->link.ble->init();
        }
    }

    (void)uart_link_init(&ctx->uart_link);
    (void)link_controller_start(&ctx->link);

    if (ctx->hal.wdt != NULL && ctx->hal.wdt->enable != NULL) {
        ctx->hal.wdt->enable();
    }

    /* USB 由主控直连，RF 不启动模组 USB 事件桥。 */
}

/*
 * BLE 协议栈调度和睡眠原来写在主循环里。
 * 留在组装根里，SDK 依赖才能只出现在顶层。
 */
static void run_stack_and_sleep(void)
{
    if (ble_stack_schedule_allow()) {
        ble_stack_schedule();
    }
    if (!s_stack_sleep_disabled) {
        GLOBAL_INT_DISABLE();
        if (ble_stack_sleep_check() == 2) {
            ble_stack_enter_sleep();
        }
        GLOBAL_INT_RESTORE();
        ble_stack_schedule_backward();
    }
}

void app_run(system_context_t *ctx)
{
    uint32_t now_ms;

    if (ctx == NULL || !ctx->is_initialized) {
        return;
    }
    for (;;) {
        now_ms = ctx->hal.system->get_tick_ms();

        hal_uart_poll_tx_complete();
        uart_link_tick(&ctx->uart_link, now_ms);
        uart_link_poll(&ctx->uart_link); /* 解码与派发，接收走中断。 */
        if (s_wake_reboot_pending) {
            uint32_t waited = (uint32_t)(now_ms - s_wake_reboot_at_ms);

            /* 等 WAKEUP/STATUS 发完再复位；极端情况下 200ms 兜底。 */
            if (waited >= 200u ||
                (waited >= 20u && !uart_link_is_busy(&ctx->uart_link))) {
                fr_boot_reset();
            }
        }
        if (s_enter_boot_pending) {
            /* 等 ACK 发完再软复位，BOOT 依据持久化 REQUEST 驻留收包模式。 */
            if ((uint32_t)(now_ms - s_enter_boot_at_ms) >= 20u &&
                !uart_link_is_busy(&ctx->uart_link)) {
                fr_boot_reset();
            }
            if (ctx->hal.wdt != NULL && ctx->hal.wdt->feed != NULL) {
                ctx->hal.wdt->feed();
            }
            run_stack_and_sleep();
            continue;
        }
        if (s_deep_sleep_pending) {
            /* 等 ACK 发完再进真正深睡；主控通过协议 UART RX 唤醒。 */
            if ((uint32_t)(now_ms - s_deep_sleep_at_ms) >= 20u &&
                !uart_link_is_busy(&ctx->uart_link)) {
                protocol_v2_event_t event;
                bool slept;

                s_deep_sleep_pending = false;
                                /*
                 * 这两种情形对主控来说都是「模块已经醒了」，都必须回 EVENT_WAKEUP：
                 *   1) 真睡下去并被 UART RX 唤醒；
                 *   2) 协议栈还没排空、或主控的唤醒脉冲在入睡之前就到了，
                 *      这一次根本没睡成 —— 模块本来就在运行，
                 *      不回事件会让主控误以为它还睡着，只能反复补发脉冲。
                 */
                slept = platform_deep_sleep_enter();
                now_ms = ctx->hal.system->get_tick_ms();
                ctx->last_status_publish_ms = now_ms;
                (void)link_controller_wake_from_deep_sleep(&ctx->link);
                memset(&event, 0, sizeof(event));
                event.event_id = PROTOCOL_V2_EVT_WAKEUP;
                event.param_len = 1u;
                event.params[0] = 0u;   /* 0 = UART RX 唤醒 */
                (void)uart_link_send_event(&ctx->uart_link, &event);
                publish_status(ctx);
                if (slept) {
                                        /*
                     * 真睡过就必须复位：深睡唤醒后 SDK 的 flash 命令通道失效，
                     * 协议栈在 ENC 完成时写 bond 会永久卡死（WDT 复位表现为
                     * 「唤醒后约 5s 掉链、再二次回连」）。这里先让 WAKEUP/STATUS
                     * 发完，再从 PMU WDT 整机复位，用干净状态重新回连。
                     * 没睡成的那一路（脉冲早到）不碰 flash，可以继续跑。
                     */
                    s_wake_reboot_at_ms = now_ms;
                    s_wake_reboot_pending = true;
                }
            }
            if (ctx->hal.wdt != NULL && ctx->hal.wdt->feed != NULL) {
                ctx->hal.wdt->feed();
            }
            run_stack_and_sleep();
            continue;
        }

        link_controller_tick(&ctx->link, now_ms);
        power_manager_tick(&ctx->power, now_ms);
        platform_compat_poll(ctx);
        app_emit_state_events(ctx);

        if ((uint32_t)(now_ms - ctx->last_status_publish_ms) >=
            APP_STATUS_PUBLISH_INTERVAL_MS) {
            ctx->last_status_publish_ms = now_ms;
            publish_status(ctx);
        }

        if (ctx->hal.wdt != NULL && ctx->hal.wdt->feed != NULL) {
            ctx->hal.wdt->feed();
        }
        run_stack_and_sleep();
    }
}
