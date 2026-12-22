#include "bridge_app.h"
#include "bridge_hid.h"
#include "bridge_mode.h"
#include "bridge_cfg.h"
#include "bridge_power.h"
#include "bridge_log.h"
#include "bridge_port.h"
#include "bridge_rf24pair.h"
#include <string.h>

#define BRIDGE_MOD_APP "app"

#if !BRIDGE_BOARD_IS_DONGLE || defined(BRIDGE_TEST_AS_DONGLE)
static bool name_differs(const char *cur, uint8_t len, const char *def)
{
    return (len != (uint8_t)strlen(def)) || (memcmp(cur, def, len) != 0);
}

/* 上电把持久化的名称 / USB 标识下发给端口层（Dongle：USB 产品名 + VID/PID）。
 * 改 USB 标识需重新枚举，故仅在**与编译期默认值不同**时才下发，
 * 避免默认配置下每次上电都多一次 USB 重枚举。 */
static void app_apply_ident(void)
{
    const bridge_cfg_t *c = bridge_cfg_get();

    if (name_differs(bridge_cfg_ble_name(), bridge_cfg_ble_name_len(),
                     BRIDGE_BLE_NAME_DEFAULT)) {
        (void)port_set_name(BRIDGE_NAME_TARGET_BLE,
                            (const uint8_t *)bridge_cfg_ble_name(),
                            bridge_cfg_ble_name_len());
    }
    if (name_differs(bridge_cfg_usb_name(), bridge_cfg_usb_name_len(),
                     BRIDGE_USB_NAME_DEFAULT)) {
        (void)port_set_name(BRIDGE_NAME_TARGET_USB,
                            (const uint8_t *)bridge_cfg_usb_name(),
                            bridge_cfg_usb_name_len());
    }
    if (name_differs(bridge_cfg_usb_manufacturer(),
                     bridge_cfg_usb_manufacturer_len(),
                     BRIDGE_USB_MANUFACTURER_DEFAULT)) {
        (void)port_set_name(BRIDGE_NAME_TARGET_USB_MANUFACTURER,
                            (const uint8_t *)bridge_cfg_usb_manufacturer(),
                            bridge_cfg_usb_manufacturer_len());
    }
    if ((c->usb_vid != (uint16_t)BRIDGE_USB_VID) ||
        (c->usb_pid != (uint16_t)BRIDGE_USB_PID)) {
        (void)port_set_usb_ids(c->usb_vid, c->usb_pid);
    }
}
#endif

/* 上电顺序：日志 → GPIO → 配置 → HID → 电量 → 模式
 *  - GPIO 必须先于 mode_init（未用引脚先归位，避免切射频期间悬空） */
void bridge_app_init(void)
{
    bridge_log_init(BRIDGE_LOG_BAUD);
    port_gpio_init();

    (void)bridge_cfg_init();
    bridge_log_set_level(bridge_cfg_get()->log_level);
    bridge_rf24pair_init();     /* 2.4G 绑定记录掉电装载（mode_init 要用） */
#if !BRIDGE_BOARD_IS_DONGLE || defined(BRIDGE_TEST_AS_DONGLE)
    app_apply_ident();
#endif
    /* FR Dongle 在随后 USB init 中直接装载配置，启动前不重枚举。 */

    bridge_hid_init();
    bridge_power_init();
    bridge_mode_init();

    LOG_I(BRIDGE_MOD_APP, "bridge fw %s ready as %s",
          BRIDGE_FW_VERSION, BRIDGE_BOARD_NAME);
}

void bridge_app_poll(void)
{
    bridge_mode_poll();
#if BRIDGE_BOARD_IS_DONGLE
    bridge_fr2012a_command_poll();
#endif
}
