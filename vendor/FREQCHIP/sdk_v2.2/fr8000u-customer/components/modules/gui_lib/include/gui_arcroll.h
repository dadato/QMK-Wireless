#ifndef _GUI_ARC_ROLL_H_
#define _GUI_ARC_ROLL_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "stdint.h"
#include "gui_core.h"

#define SAME_POINT_THR 3
#define SLIDE_TWO_PAGE      60

typedef enum
{
    SLIDE_FROM,
    SLIDE_PAGE,
    HOLD_SLIDE,
} SLIDE_TYPE;

typedef struct
{
    int16_t delaY;
    int16_t offset_Y;
    int16_t old_offset_Y;
    int16_t total_delaY;
    int16_t offset_num;
    int16_t linear_0;
    int16_t linear_1;
    uint16_t slide_direction;
    SLIDE_TYPE slide_type;

} UI_ArcRollTypeDef;

typedef struct
{
    int16_t total_delaY;
    int16_t offset_num;
    int16_t linear_0;
    int16_t linear_1;
} UI_LinearArcRollTypeDef;

void gui_ArcRoll_RtkTouchProcess(RtkTouchRawData_t *TouchData, UI_MenuTypeDef *pView);
void gui_ArcRoll_RtkTouchProcess_musiclist(RtkTouchRawData_t *TouchData, UI_MenuTypeDef *pView);
void rtl_gui_arcroll_menu_roll(UI_MenuTypeDef *ui_cur, void *p_ui_cur_argv, \
                               int16_t from_y, int16_t to_y);
UI_MenuTypeDef *rtl_gui_arcroll_menu_real_slide(void);
UI_MenuTypeDef *rtl_gui_arcroll_menu_real_slide_page(void);
void rtl_gui_arcroll_menu_slide_page(UI_MenuTypeDef *ui_cur, void *p_ui_cur_argv, \
                                     int16_t from_y, int16_t to_y);

#ifdef __cplusplus
}
#endif

#endif /* _GUI_ARC_ROLL_ */

