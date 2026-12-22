#ifndef _GUI_ROLL_H_
#define _GUI_ROLL_H_

#ifdef __cplusplus
extern "C" {
#endif
#include "stdint.h"
#include "stdbool.h"
#include "rtl876x.h"
#include "wristband_gui.h"

#if (LCD_HIGHT == 454)
#define WIDGET_X_POS 100
#define WIDGET_Y_POS 46
#define STRING_X_POS 100 + 60
#define STRING_Y_POS 46 + 8
#define STRING_WIDTH 240
#define STRING_HIGHT 32
#elif (LCD_HIGHT == 320)
#define WIDGET_X_POS 30
#define WIDGET_Y_POS 26
#define STRING_X_POS 30 + 60
#define STRING_Y_POS 26 + 8
#define STRING_WIDTH 240
#define STRING_HIGHT 32
#elif (LCD_HIGHT == 390)
#define WIDGET_X_POS 60
#define WIDGET_Y_POS 46
#define STRING_X_POS 60 + 60
#define STRING_Y_POS 46 + 8
#define STRING_WIDTH 240
#define STRING_HIGHT 32
#elif ((LCD_HIGHT == 360)||(LCD_HIGHT == 385))
#define WIDGET_X_POS 60
#define WIDGET_Y_POS 36
#define STRING_X_POS 60 + 60
#define STRING_Y_POS 36 + 8
#define STRING_WIDTH 240
#define STRING_HIGHT 32
#endif

uint8_t rtl_gui_show_string_roll(UI_WidgetTypeDef *icon_font, int16_t detal_x, int16_t detal_y,
                                 int Zs,
                                 int Ze, uint8_t *writebuf);

#ifdef __cplusplus
}
#endif

#endif /* _GUI_ROLL_H_ */
