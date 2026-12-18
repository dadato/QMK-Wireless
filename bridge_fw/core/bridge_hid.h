/* HID 辅助层：断链/切模式时向主机做全键释放 */
#ifndef BRIDGE_HID_H
#define BRIDGE_HID_H

#include "bridge_config.h"
#include "bridge_types.h"

void     bridge_hid_init(void);

/* 全键释放：键盘/Consumer/System/鼠标/NKRO 各推一帧全 0 给 USB 主机 */
int      bridge_hid_release_all(void);

#endif /* BRIDGE_HID_H */
