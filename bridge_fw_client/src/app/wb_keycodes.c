/* Custom keycodes for the wireless bridge client (optional layer). */
#include "wb_keycodes.h"
#include "wb_session.h"

#include "quantum.h"

bool wb_process_record(uint16_t keycode, keyrecord_t *record) {
    if (keycode < WB_KC_BLE || keycode > WB_PROFILE_3) {
        return true;
    }
    if (record->event.pressed) {
        switch (keycode) {
            case WB_KC_BLE:
                wb_mode_request(WB_MODE_BLE);
                return false;
            case WB_KC_2G4:
                wb_mode_request(WB_MODE_2G4);
                return false;
            case WB_PAIR:
                wb_pair();
                return false;
            /* BLE multi-host (stage 2): host slot switching。 */
            case WB_PROFILE_1:
                wb_profile_request(1u);
                return false;
            case WB_PROFILE_2:
                wb_profile_request(2u);
                return false;
            case WB_PROFILE_3:
                wb_profile_request(3u);
                return false;
            default:
                break;
        }
    }
    return false;
}
