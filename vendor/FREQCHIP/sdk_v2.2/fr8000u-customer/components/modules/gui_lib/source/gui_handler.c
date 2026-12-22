/**
*****************************************************************************************
*     Copyright(c) 2017, Realtek Semiconductor Corporation. All rights reserved.
*****************************************************************************************
   * @file      gui_handler.c
   * @brief
   * @author    howie
   * @date      2019-12-26
   * @version   v1.0
   **************************************************************************************
   * @attention
   * <h2><center>&copy; COPYRIGHT 2017 Realtek Semiconductor Corporation</center></h2>
   **************************************************************************************
  */

/*============================================================================*
 *                              Header Files
 *============================================================================*/
#include <os_msg.h>
#include <os_task.h>
#include <os_sync.h>
#include <gui_task.h>
#include <app_msg.h>
#include "os_timer.h"
#include "trace.h"
#include "string.h"
#include "wristband_global_data.h"
#include "hub_display.h"
#include "gui_handler.h"
#include "os_timer.h"
#include "touch_algorithm.h"
#include "gui_common_menu.h"
#include "gui_arcroll.h"
#include "gui_slide.h"

UI_MenuTypeDef       CacheCurrentView;
UI_MenuTypeDef       *pTaskCurrentView = NULL;
static uint32_t      MenuTimeMs = 0;
#ifdef OS_PORT_TO_FREERTOS
extern TimerHandle_t gui_task_dynamic_timer;
extern TimerHandle_t gui_task_display_timer;
extern TimerHandle_t gui_task_page_switch_timer;
extern TimerHandle_t gui_task_roll_switch_timer;
#else
extern void          *gui_task_dynamic_timer;
extern void          *gui_task_display_timer;
extern void          *gui_task_page_switch_timer;
extern void          *gui_task_roll_switch_timer;
#endif
extern UI_MenuTypeDef g_cur_menu;
extern UI_MenuTypeDef g_sub_menu;
extern UI_MenuTypeDef g_par_menu;
extern UI_ArcRollTypeDef roll_struct;





void gui_event_new_view_handler(T_RTK_GUI_EVENT *msg)
{
    APP_PRINT_INFO0("[RTK GUI HANDLER] new view");
    wristband_display_power_on();
    wristband_display_enable();
#ifdef OS_PORT_TO_FREERTOS
    xTimerStop(gui_task_display_timer, 0);
    xTimerStop(gui_task_dynamic_timer, 0);
#else
    os_timer_stop(&gui_task_display_timer);
    os_timer_stop(&gui_task_dynamic_timer);
#endif
    
    if (msg->u.param == 0)
    {
        DBG_DIRECT("NEW MENU POINT NULL!!!!");
        DBG_DIRECT("[!!!GUI ERROR!!!]");
        while (1);
    }

    memcpy(&CacheCurrentView, (UI_MenuTypeDef *)msg->u.param, sizeof(UI_MenuTypeDef));
    pTaskCurrentView = &CacheCurrentView;


    if ((pTaskCurrentView != NULL) && (pTaskCurrentView->constructor_cb != NULL))
    {
        pTaskCurrentView->pMenuTime = &MenuTimeMs;
        *(pTaskCurrentView->pMenuTime) = 0;
        pTaskCurrentView->psram_has_up_cache = false;
        pTaskCurrentView->psram_has_down_cache = false;
        pTaskCurrentView->psram_has_left_cache = false;
        pTaskCurrentView->psram_has_right_cache = false;
        pTaskCurrentView->psram_has_center_cache = false;
        pTaskCurrentView->constructor_cb(pTaskCurrentView, NULL, NULL);
    }

}

void gui_event_timer_handler(T_RTK_GUI_EVENT *msg)
{
    APP_PRINT_INFO1("[RTK GUI HANDLER] timer sub = %d", msg->subtype);
    switch (msg->subtype)
    {
    case GUI_TIMER_DISPLAY_CB:
        {
            if ((pTaskCurrentView != NULL) && (pTaskCurrentView->display_cb != NULL))
            {
                pTaskCurrentView->display_cb(pTaskCurrentView, &g_cur_menu, NULL);
            }
#ifdef OS_PORT_TO_FREERTOS
            xTimerStop(gui_task_display_timer, 0);
            xTimerStop(gui_task_dynamic_timer, 0);
#else
            os_timer_stop(&gui_task_display_timer);
            os_timer_stop(&gui_task_dynamic_timer);
#endif
            wristband_display_power_off();
            pTaskCurrentView = NULL;// we also can clear queue here , todo by howie
            break;
        }
    case GUI_TIMER_DYNAMIC_CB:
        {
            if ((pTaskCurrentView != NULL) && (pTaskCurrentView->dynamic_cb != NULL))
            {
                *(pTaskCurrentView->pMenuTime) = *(pTaskCurrentView->pMenuTime) + GUI_TASK_DYNAMIC_TIMER_INTERVAL;
                pTaskCurrentView->dynamic_cb(pTaskCurrentView, &g_cur_menu, NULL);
            }
            break;
        }
    case GUI_TIMER_SLIDE_CB:
        {
            UI_MenuTypeDef *p_menu = rtl_gui_menu_real_slide();
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_page_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_page_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL);
#endif
            if (p_menu != NULL)
            {
                pTaskCurrentView->destructor_cb(pTaskCurrentView, NULL, NULL);
                T_RTK_GUI_EVENT p_msg;
                p_msg.type = GUI_EVENT_NEW_VIEW;
                p_msg.u.param = (uint32_t)p_menu;
                post_event_to_gui_task(&p_msg, __LINE__);
#ifdef OS_PORT_TO_FREERTOS
                xTimerStop(gui_task_page_switch_timer, 0);
#else
                os_timer_stop(&gui_task_page_switch_timer);
#endif
            }
            break;
        }
    case GUI_TIMER_ROLL_CB:
        {
            UI_MenuTypeDef *p_menu = NULL;
            if (roll_struct.slide_type == SLIDE_FROM)
            {
                p_menu = rtl_gui_arcroll_menu_real_slide();
            }
            else if (roll_struct.slide_type == SLIDE_PAGE)
            {
                p_menu = rtl_gui_arcroll_menu_real_slide_page();
            }
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_roll_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_roll_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL);
#endif
            if (p_menu != NULL)
            {
                pTaskCurrentView->constructor_cb(pTaskCurrentView, NULL, &roll_struct);
#ifdef OS_PORT_TO_FREERTOS
                xTimerStop(gui_task_roll_switch_timer, 0);
#else
                os_timer_stop(&gui_task_roll_switch_timer);
#endif
            }
            break;
        }
    case GUI_TIMER_DISPLAY_START:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_display_timer, GUI_TASK_DISPLAY_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_display_timer, GUI_TASK_DISPLAY_TIMER_INTERVAL);
#endif
            break;
        }
    case GUI_TIMER_DYNAMIC_START:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_dynamic_timer, GUI_TASK_DYNAMIC_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_dynamic_timer, GUI_TASK_DYNAMIC_TIMER_INTERVAL);
#endif
            break;
        }
    case GUI_TIMER_SLIDE_START:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_page_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_page_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL);
#endif
            break;
        }
    case GUI_TIMER_ROLL_START:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerChangePeriod(gui_task_roll_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL, 0);
#else
            os_timer_restart(&gui_task_roll_switch_timer, GUI_TASK_SLIDE_TIMER_INTERVAL);
#endif
            break;
        }
    case GUI_TIMER_DISPLAY_STOP:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerStop(gui_task_display_timer, 0);
#else
            os_timer_stop(&gui_task_display_timer);
#endif
            break;
        }
    case GUI_TIMER_DYNAMIC_STOP:
        {
#ifdef OS_PORT_TO_FREERTOS
            xTimerStop(gui_task_dynamic_timer, 0);
#else
            os_timer_stop(&gui_task_dynamic_timer);
#endif
            break;
        }
    default:
        break;
    }
}


void gui_event_frame_sync_handler(T_RTK_GUI_EVENT *msg)
{
    APP_PRINT_INFO0("[RTK GUI HANDLER] frame sync");
    rtl_gui_lcd_update_internal();
}


void gui_event_touch_handler(T_RTK_GUI_EVENT *msg)
{
    //APP_PRINT_INFO0("[RTK GUI HANDLER] touch");
    if ((pTaskCurrentView != NULL) && (pTaskCurrentView->touch_func != NULL))
    {
        RtkTouchRawData_t touch = msg->u.touch_raw;
//        RtkTouchProcess(&touch, pTaskCurrentView);
//        if (memcmp(pTaskCurrentView->name, gui_get_menu_addr_by_name("UTEFunctionMenu")->name,
//                   strlen(gui_get_menu_addr_by_name("UTEFunctionMenu")->name)) == 0)
//        {
//            gui_ArcRoll_RtkTouchProcess(&touch, pTaskCurrentView);
//        }
//        else
        if (memcmp(pTaskCurrentView->name, "MusicList", 9) == 0 ||
            memcmp(pTaskCurrentView->name, "SourceMode", 10) == 0)
        {
            gui_ArcRoll_RtkTouchProcess_musiclist(&touch, pTaskCurrentView);
        }
        else
        {
            RtkTouchProcess(&touch, pTaskCurrentView);
        }
#ifdef OS_PORT_TO_FREERTOS
        xTimerChangePeriod(gui_task_display_timer, GUI_TASK_DISPLAY_TIMER_INTERVAL, 0);
#else
        os_timer_restart(&gui_task_display_timer, GUI_TASK_DISPLAY_TIMER_INTERVAL);
#endif
    }
//    else if ((wristbandMenuStatus.DisplayActiveFlag == false) || (pTaskCurrentView == NULL))
//    {
//        T_RTK_GUI_EVENT p_msg;
//        p_msg.type = GUI_EVENT_NEW_VIEW;
//        p_msg.u.param = (uint32_t)(UI_MenuTypeDef *)gui_get_menu_addr_by_name("TempTest0");
//        post_event_to_gui_task(&p_msg, __LINE__);
//    }
}
void gui_event_button_handler(T_RTK_GUI_EVENT *msg)
{
//    APP_PRINT_INFO0("[RTK GUI HANDLER] button");
//    if ((pTaskCurrentView != NULL) && (pTaskCurrentView->button_func != NULL))
//    {
//        APP_PRINT_INFO2("file = %s, line = %d", TRACE_STRING(__FILE__), __LINE__);
//        pTaskCurrentView->button_func(pTaskCurrentView, msg->subtype);
//    }
//    else if ((msg->subtype == RELEASE_BUTTON_0) && ((wristbandMenuStatus.DisplayActiveFlag == false) ||
//                                                    (pTaskCurrentView == NULL)))
//    {
//        T_RTK_GUI_EVENT p_msg;
//        p_msg.type = GUI_EVENT_NEW_VIEW;
//        p_msg.u.param = (uint32_t)(UI_MenuTypeDef *)gui_get_menu_addr_by_name("TempTest0");
//        post_event_to_gui_task(&p_msg, __LINE__);
//    }
}


/** @} */ /* End of group IO_TASK */
/** @} */ /* End of group PERIPH_DEMO */

