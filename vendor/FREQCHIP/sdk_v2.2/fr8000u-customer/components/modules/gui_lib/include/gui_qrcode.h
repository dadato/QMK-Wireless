#ifndef _GUI_QRCODE_H_
#define _GUI_QRCODE_H_

#ifdef __cplusplus
extern "C" {
#endif
#include "wristband_gui.h"

void EnlargeDrawPoint(uint8_t *buf, uint8_t *displaybuffer);
void rtl_gui_show_qrcode(UI_WidgetTypeDef *icon_qrcode, int16_t detal_x, int16_t detal_y, int Zs,
                         int Ze, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* _GUI_QRCODE_H_ */





