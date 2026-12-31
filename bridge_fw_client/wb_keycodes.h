/* Custom keycodes for the wireless bridge client (optional layer). */
#pragma once

#include "quantum.h"

bool wb_process_record(uint16_t keycode, keyrecord_t *record);

/* 只保留实际下发到键位上的无线键码，编号从 QK_KB_0 连续排列，
 * 与 via.json 的 customKeycodes 顺序一一对应；未使用的模式循环/切 USB/
 * 解绑当前槽/复位模组/主机槽切换等键码已删除，需要时再加回并同步调大数组。 */
enum wb_keycodes {
    WB_KC_BLE = QK_KB_0, /* switch to BLE radio */
    WB_KC_2G4,           /* switch to 2.4G radio */
    WB_PAIR,             /* enter pairing for the active radio */
    WB_PROFILE_1,        /* BLE host slot 1 (explicit) */
    WB_PROFILE_2,        /* BLE host slot 2 (explicit) */
    WB_PROFILE_3,        /* BLE host slot 3 (explicit) */
};
