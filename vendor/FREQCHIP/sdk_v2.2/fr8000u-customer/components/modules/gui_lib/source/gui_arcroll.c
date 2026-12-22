/*********************************************************************************************************
*               Copyright(c) 2018, Realtek Semiconductor Corporation. All rights reserved.
**********************************************************************************************************
* @file
* @brief
* @details
* @author
* @date
* @version
*********************************************************************************************************
*/
#include "trace.h"
#include "string.h"
#include "stdlib.h"
#include "wristband_gui.h"
#include "gui_slide.h"
#include "gui_core.h"
#include "gui_arcroll.h"
#include "gui_task.h"

#if (LCD_HIGHT == 454)
#define SLIDE_OFFSET 60
#elif (LCD_HIGHT == 320)
#define SLIDE_OFFSET 30
#elif (LCD_HIGHT == 390)
#define SLIDE_OFFSET 30
#elif ((LCD_HIGHT == 360)||(LCD_HIGHT == 385))
#define SLIDE_OFFSET 30
#endif

static int16_t slide_from_y;
static int16_t slide_to_y;
static int16_t slide_current_y;
static UI_MenuTypeDef *slide_ui_cur;
static void *p_slide_cur_argv;

static RtkTouchRawData_t x_min_record = {0};
static RtkTouchRawData_t y_min_record = {0};
static RtkTouchRawData_t x_max_record = {0};
static RtkTouchRawData_t y_max_record = {0};
static RtkTouchRawData_t first_record = {0};
static bool touch_start = true;
static RtkTouchInfo_t temp;
static RtkTouchInfo_t *info = &temp;
static UI_ArcRollTypeDef p;
extern UI_MenuTypeDef   *pListRollView;
void gui_ArcRoll_RtkTouchProcess(RtkTouchRawData_t *TouchData, UI_MenuTypeDef *pView)
{
#if 0
    APP_PRINT_INFO4("y = %d;count = %d;press_flag= %d; first_record.y = %d", \
                    TouchData->y, TouchData->counter, \
                    TouchData->pressFlag, first_record.y);
#endif
    if ((pView == NULL) || ((TouchData->counter) < 2))
    {
        return;
    }

    if (touch_start)
    {
        x_min_record = *TouchData;
        x_max_record = *TouchData;
        y_min_record = *TouchData;
        y_max_record = *TouchData;
        first_record = *TouchData;
        info->type = TOUCH_INVALIDE;
        touch_start = false;
    }
    else
    {
        if (TouchData->x < x_min_record.x)
        {
            x_min_record = *TouchData;
        }
        if (TouchData->y < x_min_record.y)
        {
            y_min_record = *TouchData;
        }
        if (TouchData->x > x_max_record.x)
        {
            x_max_record = *TouchData;
        }
        if (TouchData->y > x_max_record.y)
        {
            y_max_record = *TouchData;
        }
    }

    info->deltaX = TouchData->x - first_record.x;
    info->deltaY = TouchData->y - first_record.y;
    info->x = first_record.x;
    info->y = first_record.y;
    if (TouchData->pressFlag == true)
    {
        if (
            ((x_max_record.x - x_min_record.x) >= SAME_POINT_THR) || \
            ((y_max_record.y - y_min_record.y) >= SAME_POINT_THR)
        )
        {
            if (TouchData->counter >= 8)
            {
                if (info->type == TOUCH_INVALIDE)
                {
                    if (abs(info->deltaX) <= abs(info->deltaY))
                    {
                        info->type = TOUCH_HOLD_Y;
                    }
                }
                pView->touch_func(pView, info);
            }
        }
    }
    else
    {
        if (
            ((x_max_record.x - x_min_record.x) < SAME_POINT_THR) && \
            ((y_max_record.y - y_min_record.y) < SAME_POINT_THR)
        )
        {
            if (TouchData->counter < 200)
            {
                for (int8_t i = (pView->current_max_widget - 1); i >= 0; i--)
                {
                    if (pView->pWidgetList[i].touch_capability == true)
                    {
                        if ((pView->pWidgetList[i].x < TouchData->x) && \
                            ((pView->pWidgetList[i].x + pView->pWidgetList[i].width) > TouchData->x) && \
                            (pView->pWidgetList[i].y < TouchData->y) && \
                            ((pView->pWidgetList[i].y + pView->pWidgetList[i].hight) > TouchData->y))
                        {
                            //APP_PRINT_INFO0("[Touch Test]-->short button test!!]");
                            pView->pWidgetList[i].widget_touch_func(SHORT_TOUCH_BUTTON);
                            break;
                        }
                    }
                }
            }
        }
        else
        {
            if (TouchData->counter < 15)
            {
                if (abs(info->deltaX) <= abs(info->deltaY))
                {
                    if (TouchData->y < first_record.y)
                    {
                        if (abs(info->deltaY) > SLIDE_TWO_PAGE)
                        {
                            info->type = TOUCH_DOWN_SLIDE_TWO_PAGE;
                        }
                        else
                        {
                            info->type = TOUCH_DOWN_SLIDE;
                        }
                    }
                    else
                    {
                        if (abs(info->deltaY) > SLIDE_TWO_PAGE)
                        {
                            info->type = TOUCH_UP_SLIDE_TWO_PAGE;
                        }
                        else
                        {
                            info->type = TOUCH_UP_SLIDE;
                        }
                    }
                }
            }
            else
            {
                if (info->type == TOUCH_HOLD_Y)
                {
                    info->type = TOUCH_ORIGIN_FROM_Y;
                }
            }
//            APP_PRINT_INFO4("algorithm info->type = %d, info->detalX = %d, info->speed = %d, y_min_record.y = %d",
//                            \
//                            info->type, info->deltaX, info->speed, y_min_record.y);
            pView->touch_func(pView, info);
        }
        touch_start = true;
    }
}

void gui_ArcRoll_RtkTouchProcess_musiclist(RtkTouchRawData_t *TouchData, UI_MenuTypeDef   *pView)
{
#if ENABLE_TOUCH_DEBUG1
    APP_PRINT_INFO5("x= %d;y=%d;count=%d;RTC counter = %d;press_flag= %d", \
                    TouchData->x, TouchData->y, TouchData->counter, TouchData->rtc_counter, \
                    TouchData->pressFlag);
#endif

    if ((pListRollView == NULL) || ((TouchData->counter) < 2))
    {
        return;
    }
//    for (uint8_t i = 0; i < 4; i++)
//    {
//        APP_PRINT_INFO2("pListRollView->pWidgetList[%d].addr %b",i,TRACE_BINARY(6,(uint8_t *)pListRollView->pWidgetList[i].u.string_mem.font_string_addr));
//        APP_PRINT_INFO2("return_menu->pWidgetList[%d].hight %d",i,pListRollView->pWidgetList[i].hight);
//        APP_PRINT_INFO2("return_menu->pWidgetList[%d].touch_capability %d",i,pListRollView->pWidgetList[i].touch_capability);
//        APP_PRINT_INFO2("return_menu->pWidgetList[%d].touch_capability %d",i,pListRollView->pWidgetList[i].);
//        APP_PRINT_INFO2("pListRollView->pWidgetList[%d].y %d",i,pListRollView->pWidgetList[i].y);
//    }
    if (touch_start)
    {
        x_min_record = *TouchData;
        x_max_record = *TouchData;
        y_min_record = *TouchData;
        y_max_record = *TouchData;
        first_record = *TouchData;
        info->type = TOUCH_INVALIDE;
        touch_start = false;
    }
    else
    {
        if (TouchData->x < x_min_record.x)
        {
            x_min_record = *TouchData;
        }
        if (TouchData->y < x_min_record.y)
        {
            y_min_record = *TouchData;
        }
        if (TouchData->x > x_max_record.x)
        {
            x_max_record = *TouchData;
        }
        if (TouchData->y > x_max_record.y)
        {
            y_max_record = *TouchData;
        }
    }


    info->deltaX = TouchData->x - first_record.x;
    info->deltaY = TouchData->y - first_record.y;
    info->x = first_record.x;
    info->y = first_record.y;
    if (TouchData->pressFlag == true)
    {
        if (
            ((x_max_record.x - x_min_record.x) >= 3) || \
            ((y_max_record.y - y_min_record.y) >= 3)
        )
        {
            if (TouchData->counter >= 15)
            {
                if (info->type == TOUCH_INVALIDE)
                {
                    if (abs(info->deltaX) >= abs(info->deltaY))
                    {
                        info->type = TOUCH_HOLD_X;
                    }
                    else
                    {
                        info->type = TOUCH_HOLD_Y;
                    }
                }

                pListRollView->touch_func(pView, info);
            }

        }

        if (TouchData->counter == 200)
        {
            if (
                ((x_max_record.x - x_min_record.x) < 3) && \
                ((y_max_record.y - y_min_record.y) < 3)
            )
            {
                for (uint8_t i = 0; i < pListRollView->current_max_widget; i++)
                {
                    if (pListRollView->pWidgetList[i].touch_capability == true)
                    {
                        if ((pListRollView->pWidgetList[i].x < TouchData->x) && \
                            ((pListRollView->pWidgetList[i].x + pListRollView->pWidgetList[i].width) > TouchData->x) && \
                            (pListRollView->pWidgetList[i].y < TouchData->y) && \
                            ((pListRollView->pWidgetList[i].y + pListRollView->pWidgetList[i].hight) > TouchData->y))
                        {
                            pListRollView->pWidgetList[i].widget_touch_func(LONG_TOUCH_BUTTON);
                            break;
                        }
                    }
                }
            }
        }

    }
    else
    {
        if (
            ((x_max_record.x - x_min_record.x) < 3) && \
            ((y_max_record.y - y_min_record.y) < 3)
        )
        {
            if (TouchData->counter < 200)
            {
                for (int8_t i = (pListRollView->current_max_widget - 1); i >= 0; i--)
                {
                    if (pListRollView->pWidgetList[i].touch_capability == true)
                    {
                        if ((pListRollView->pWidgetList[i].x < TouchData->x) && \
                            ((pListRollView->pWidgetList[i].x + pListRollView->pWidgetList[i].width) > TouchData->x) && \
                            (pListRollView->pWidgetList[i].y < TouchData->y) && \
                            ((pListRollView->pWidgetList[i].y + pListRollView->pWidgetList[i].hight) > TouchData->y))
                        {
                            APP_PRINT_INFO0("[Touch Test]-->short button test!!]");
                            pListRollView->pWidgetList[i].widget_touch_func(SHORT_TOUCH_BUTTON);
                            break;
                        }
                    }
                }
            }
        }
        else
        {
            if (TouchData->counter < 15)
            {
                if (abs(info->deltaX) >= abs(info->deltaY))
                {
                    if (TouchData->x < first_record.x)
                    {
                        info->type = TOUCH_LEFT_SLIDE;
                    }
                    else
                    {
                        info->type = TOUCH_RIGHT_SLIDE;
                    }
                }
                else
                {
                    if (TouchData->y < first_record.y)
                    {
                        info->type = TOUCH_DOWN_SLIDE;
                    }
                    else
                    {
                        info->type = TOUCH_UP_SLIDE;
                    }
                }
            }
            else
            {
                if (info->type == TOUCH_HOLD_X)
                {
                    if (abs(info->deltaX) > 160)
                    {
                        if (TouchData->x < first_record.x)
                        {
                            info->type = TOUCH_LEFT_SLIDE;
                        }
                        else
                        {
                            info->type = TOUCH_RIGHT_SLIDE;
                        }
                    }
                    else
                    {
                        info->type = TOUCH_ORIGIN_FROM_X;
                    }
                }
                else if (info->type == TOUCH_HOLD_Y)
                {
                    if (abs(info->deltaY) > 160)
                    {
                        if (TouchData->y < first_record.y)
                        {
                            info->type = TOUCH_DOWN_SLIDE;
                        }
                        else
                        {
                            info->type = TOUCH_UP_SLIDE;
                        }
                    }
                    else
                    {
                        info->type = TOUCH_ORIGIN_FROM_Y;
                    }
                }

            }
            pListRollView->touch_func(pView, info);
        }
        touch_start = true;
    }
}
void rtl_gui_arcroll_menu_roll(UI_MenuTypeDef *ui_cur, void *p_ui_cur_argv, \
                               int16_t from_y, int16_t to_y)
{
    slide_from_y = from_y;
    slide_to_y = to_y;
    slide_ui_cur = ui_cur;
    p_slide_cur_argv = p_ui_cur_argv;
    T_RTK_GUI_EVENT p_msg;
    p_msg.type = GUI_EVENT_TIMER;
    p_msg.subtype = GUI_TIMER_ROLL_START;
    post_event_to_gui_task(&p_msg, __LINE__);
}

UI_MenuTypeDef *rtl_gui_arcroll_menu_real_slide(void)
{
    int16_t tmp_mid_y = 0;
    slide_current_y = (slide_from_y + slide_to_y) / 2;
    slide_from_y = slide_current_y;
    tmp_mid_y = (slide_from_y + slide_to_y) / 2;

    memcpy(&p, p_slide_cur_argv, sizeof(UI_ArcRollTypeDef));

    p.delaY = slide_current_y - p.offset_Y;
    if (FrameBufferMode == FRAMEBUFFER_MODE_NONE_PSRAM)
    {
        rtl_gui_menu_update(slide_ui_cur, &p, NULL, NULL, NULL, NULL, 0, 0);
    }
    else
    {
        rtl_gui_update_detal(0, slide_current_y);
    }

    if ((slide_from_y == tmp_mid_y) || (slide_to_y == tmp_mid_y))
    {
        if (slide_to_y == 0)
        {
            return slide_ui_cur;
        }
        else if (slide_to_y >= (LCD_HIGHT - 1))
        {
            return slide_ui_cur;
        }
        else if (slide_to_y <= -(LCD_HIGHT - 1))
        {
            return slide_ui_cur;
        }
        else
        {
            return slide_ui_cur;
        }
    }
    else
    {
        return NULL;
    }
}

void rtl_gui_arcroll_menu_slide_page(UI_MenuTypeDef *ui_cur, void *p_ui_cur_argv, \
                                     int16_t from_y, int16_t to_y)
{
    slide_from_y = from_y;
    slide_to_y = to_y;
    slide_ui_cur = ui_cur;
    p_slide_cur_argv = p_ui_cur_argv;
}

UI_MenuTypeDef *rtl_gui_arcroll_menu_real_slide_page(void)
{
    if (slide_from_y == slide_to_y)
    {
        return slide_ui_cur;
    }

    slide_from_y = (slide_from_y / SLIDE_OFFSET) * SLIDE_OFFSET;

    if (slide_from_y <= slide_to_y)
    {
        if (slide_current_y + SLIDE_OFFSET > slide_to_y)
        {
            slide_current_y = slide_to_y;
        }
        else
        {
            slide_current_y = slide_from_y + SLIDE_OFFSET;
        }
    }
    else
    {
        if (slide_current_y - SLIDE_OFFSET < slide_to_y)
        {
            slide_current_y = slide_to_y;
        }
        else
        {
            slide_current_y = slide_from_y - SLIDE_OFFSET;
        }
    }

    slide_from_y = slide_current_y;

    memcpy(&p, p_slide_cur_argv, sizeof(UI_ArcRollTypeDef));

    p.delaY = slide_current_y - p.offset_Y;//40
    if (FrameBufferMode == FRAMEBUFFER_MODE_NONE_PSRAM)
    {
        rtl_gui_menu_update(slide_ui_cur, &p, NULL, NULL, NULL, NULL, 0, 0);
    }
    else
    {
        rtl_gui_update_detal(0, slide_current_y);
    }

    if (slide_from_y == slide_to_y)
    {
        return slide_ui_cur;
    }
    else
    {
        return NULL;
    }
}
