/**
*****************************************************************************************
*     Copyright(c) 2017, Realtek Semiconductor Corporation. All rights reserved.
*****************************************************************************************
   * @file      gui_task.c
   * @brief     Routines to create App task and handle events & messages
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
#include "flash_test_temp.h"



/** @addtogroup  GUI_TASK
    * @{
    */

/** @defgroup  GUI_TASK Peripheral App Task
    * @brief This file handles the implementation of application task related functions.
    *
    * Create App task and handle events & messages
    * @{
    */
/*============================================================================*
 *                              Macros
 *============================================================================*/

#define UI_TASK_PRIORITY          1        //!< Task priorities
#define UI_TASK_STACK_SIZE        256 * 4  //!<  Task stack size


/*============================================================================*
 *                              Variables
 *============================================================================*/

#ifdef OS_PORT_TO_FREERTOS
TaskHandle_t gui_task_handle = NULL;
QueueHandle_t gui_queue_handle = NULL;

TimerHandle_t gui_task_dynamic_timer     = NULL;
TimerHandle_t gui_task_display_timer     = NULL;
TimerHandle_t gui_task_page_switch_timer = NULL;
TimerHandle_t gui_task_roll_switch_timer = NULL;
#else
void *gui_task_handle = NULL;
void *gui_queue_handle = NULL;

void    *gui_task_dynamic_timer     = NULL;
void    *gui_task_display_timer     = NULL;
void    *gui_task_page_switch_timer = NULL;
void    *gui_task_roll_switch_timer = NULL;
#endif

/*============================================================================*
 *                              Functions
 *============================================================================*/
void gui_task(void *p_param);

/**
 * @brief  Initialize App task
 * @return void
 */
void gui_task_init(void)
{
#ifdef OS_PORT_TO_FREERTOS
    xTaskCreate(gui_task, "gui", UI_TASK_STACK_SIZE, NULL, (configMAX_PRIORITIES - 1), &gui_task_handle);
#else
    os_task_create(&gui_task_handle, "gui", gui_task, 0, UI_TASK_STACK_SIZE,
                   UI_TASK_PRIORITY);
#endif
}

bool post_event_to_gui_task(T_RTK_GUI_EVENT *p_msg, uint32_t line)
{
    if ((gui_queue_handle == NULL) || (gui_task_handle == NULL))
    {
        APP_PRINT_ERROR1("GUI TASK NOT Ready! line = %d", line);
        return false;
    }
#ifdef OS_PORT_TO_FREERTOS
    if (xQueueSend(gui_queue_handle, p_msg, 0xffffffff) == false)
#else
    if (os_msg_send(gui_queue_handle, p_msg, 0) == false)
#endif
    {
        APP_PRINT_ERROR1("send_io_msg_to_gui task fail io queue line = %d", line);
        return false;
    }
    return true;
}

static void rtl_gui_timer_display_callback(void)
{
    T_RTK_GUI_EVENT p_msg;
    p_msg.type = GUI_EVENT_TIMER;
    p_msg.subtype = GUI_TIMER_DISPLAY_CB;
    post_event_to_gui_task(&p_msg, __LINE__);
}

static void rtl_gui_timer_dynamic_callback(void)
{
    T_RTK_GUI_EVENT p_msg;
    p_msg.type = GUI_EVENT_TIMER;
    p_msg.subtype = GUI_TIMER_DYNAMIC_CB;
    post_event_to_gui_task(&p_msg, __LINE__);
}
static void rtl_gui_timer_slide_callback(void)
{
    T_RTK_GUI_EVENT p_msg;
    p_msg.type = GUI_EVENT_TIMER;
    p_msg.subtype = GUI_TIMER_SLIDE_CB;
    post_event_to_gui_task(&p_msg, __LINE__);
}
static void rtl_gui_timer_roll_callback(void)
{
    T_RTK_GUI_EVENT p_msg;
    p_msg.type = GUI_EVENT_TIMER;
    p_msg.subtype = GUI_TIMER_ROLL_CB;
    post_event_to_gui_task(&p_msg, __LINE__);
}

UI_MenuTypeDef *gui_get_menu_addr_by_name(const char *name)
{
    extern unsigned int Image$$GUI_MENU_DATA$$RO$$Base;
    extern unsigned int Image$$GUI_MENU_DATA$$RO$$Length;
    UI_MenuTypeDef *pRet = (void *)& Image$$GUI_MENU_DATA$$RO$$Base;
    //DBG_DIRECT("[Image$$GUI_MENU_DATA$$RO$$Base] %p", pRet);
    //DBG_DIRECT("[Image$$GUI_MENU_DATA$$RO$$Length] %d", & Image$$GUI_MENU_DATA$$RO$$Length);

    for (uint32_t i = 0; i < ((unsigned int)&Image$$GUI_MENU_DATA$$RO$$Length) / sizeof(UI_MenuTypeDef);
         i++)
    {
        if (strcmp(name, pRet->name) == 0)
        {
            DBG_DIRECT("[pRet] %s", pRet->name);
            return pRet;
        }
        pRet++;
    }
    DBG_DIRECT("[return NULL NULL NULL] %p", pRet);
    return NULL;
}

/**
 * @brief        sensor hub task
 * @param[in]    p_params    Parameters sending to the task
 * @return       void
 */

void gui_task(void *pvParameters)
{
    T_RTK_GUI_EVENT event;

#ifdef OS_PORT_TO_FREERTOS
    gui_queue_handle = xQueueCreate(0x10, sizeof(T_RTK_GUI_EVENT));
    gui_task_display_timer = xTimerCreate("display picture timer", GUI_TASK_DISPLAY_TIMER_INTERVAL, false, NULL, (TimerCallbackFunction_t)rtl_gui_timer_display_callback);
    gui_task_dynamic_timer = xTimerCreate("dynamic picture timer", GUI_TASK_DYNAMIC_TIMER_INTERVAL, true, NULL, (TimerCallbackFunction_t)rtl_gui_timer_dynamic_callback);
    gui_task_page_switch_timer = xTimerCreate("page switch timer", PAGE_SWITCH_TIMER_INTERVAL, false, NULL, (TimerCallbackFunction_t)rtl_gui_timer_slide_callback);
    gui_task_roll_switch_timer = xTimerCreate("page switch timer", PAGE_SWITCH_TIMER_INTERVAL, false, NULL, (TimerCallbackFunction_t)rtl_gui_timer_roll_callback);
#else
    os_msg_queue_create(&gui_queue_handle, 0x10, sizeof(T_RTK_GUI_EVENT));
    os_timer_create(&gui_task_display_timer, "display picture timer", 1,
                    GUI_TASK_DISPLAY_TIMER_INTERVAL, false,
                    rtl_gui_timer_display_callback);
    os_timer_create(&gui_task_dynamic_timer, "dynamic picture timer", 2,
                    GUI_TASK_DYNAMIC_TIMER_INTERVAL, true,
                    rtl_gui_timer_dynamic_callback);
    os_timer_create(&gui_task_page_switch_timer, "page switch timer", 3, PAGE_SWITCH_TIMER_INTERVAL,
                    false,
                    rtl_gui_timer_slide_callback);
    os_timer_create(&gui_task_roll_switch_timer, "page switch timer", 4, PAGE_SWITCH_TIMER_INTERVAL,
                    false,
                    rtl_gui_timer_roll_callback);
#endif

    APP_PRINT_INFO0("[RTK GUI TASK] task test");
//    extern void gui_temp_test_0();
//    gui_temp_test_0();
//    extern void gui_test_1(void);
//    gui_test_1();
//    extern void gui_main(void);
//    gui_main();
//    extern void gui_ROLLFunction(void);
//    gui_ROLLFunction();
    extern void gui_test_0(void);
    gui_test_0();
    while (true)
    {
#ifdef OS_PORT_TO_FREERTOS
        if (xQueueReceive(gui_queue_handle, &event, 0xFFFFFFFF) == true)
#else
        if (os_msg_recv(gui_queue_handle, &event, 0xFFFFFFFF) == true)
#endif
        {
            gui_task_handle_event(&event);
        }
    }
}


void gui_task_handle_event(T_RTK_GUI_EVENT *event)
{
    switch (event->type)
    {
#ifdef  TASK_HANG_TEST
    case GUI_AUTO_TEST:
        {
            extern uint32_t auto_test_count;
            APP_PRINT_INFO1("gui task auto test: %d", auto_test_count);
            break;
        }
#endif
    case GUI_EVENT_NEW_VIEW:
        {
            gui_event_new_view_handler(event);
            break;
        }
    case GUI_EVENT_FRAME_SYNC:
        {
            gui_event_frame_sync_handler(event);
            break;
        }
    case GUI_EVENT_TIMER:
        {
            gui_event_timer_handler(event);
            break;
        }
    case GUI_EVENT_TOUCH:
        {
            gui_event_touch_handler(event);
            break;
        }
    case GUI_EVENT_BUTTON:
        {
            gui_event_button_handler(event);
            break;
        }
//        case GUI_EVENT_SET_CB:
//        {
//            gui_event_set_cb(event);
//            break;
//        }
    default:
        break;
    }
}

/** @} */ /* End of group IO_TASK */
/** @} */ /* End of group PERIPH_DEMO */

