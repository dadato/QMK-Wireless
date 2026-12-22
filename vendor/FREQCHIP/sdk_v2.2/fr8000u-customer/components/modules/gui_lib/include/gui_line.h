#ifndef _GUI_LINE_H_
#define _GUI_LINE_H_

#ifdef __cplusplus
extern "C" {
#endif
#include "stdint.h"
#include "stdbool.h"
#include "rtl876x.h"
#include "wristband_gui.h"

typedef struct _UI_LineTypeDef
{
    uint16_t x0;
    uint16_t x1;
    uint16_t y0;
    uint16_t y1;
    uint32_t color_line;
    uint32_t color_graph;
} UI_LineTypeDef;

void DrawPoint(uint16_t col, uint16_t row, uint16_t pos_x, uint16_t pos_y, uint16_t width,
               uint16_t hight, uint16_t color_line, uint16_t color_graph, uint8_t *displaybuf);
void DrawLine(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1, uint16_t pos_x,
              uint16_t pos_y, uint16_t width, uint16_t hight, uint16_t color_line, uint16_t color_graph,
              uint8_t *displaybuf);
uint8_t rtl_gui_show_line(UI_WidgetTypeDef *widget, int16_t detal_x, int16_t detal_y, int Zs,
                          int Ze, uint8_t *buf);

#ifdef __cplusplus
}
#endif

#endif /* _GUI_LINE_H_ */
