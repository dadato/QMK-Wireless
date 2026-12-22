#include <stdint.h>
#include <string.h>

#include "sys_utils.h"
#include "os_task.h"
#include "os_msg_q.h"
#include "os_timer.h"
#include "os_mem.h"
#include "co_log.h"
#include "at_recv_cmd.h"

// Log tag for timer module
const char *timer_tag = "TIMER";

// Timer message types
typedef enum {
    TIMER_MSG_EXIT_TRANSPARENT_STOP,
    TIMER_MSG_EXIT_TRANSPARENT_START,
} timer_msg_t;

// Timer task event structure
typedef struct {
    timer_msg_t msg_type;
    uint32_t param;
} timer_event_t;

// Global timer task ID
static uint16_t g_timer_task_id = 0;

/*********************************************************************
 * @fn      timer_task_func
 *
 * @brief   Task to handle timer messages posted from UART interrupt
 *
 *
 * @param   msg - message to be handled by this task
 *
 *
 * @return  None
 */
int timer_task_func(os_event_t *msg)
{
    timer_event_t *timer_evt = (timer_event_t *)msg->param;

    switch(timer_evt->msg_type) {
        case TIMER_MSG_EXIT_TRANSPARENT_STOP:
            at_timer_stop_exit_transparent();
            break;

        case TIMER_MSG_EXIT_TRANSPARENT_START:
            at_timer_start_exit_transparent();
            break;

        default:
            break;
    }

    os_free(timer_evt);
    return (EVT_CONSUMED);
}

/*********************************************************************
 * @fn      timer_task_init
 *
 * @brief   Initialize timer task
 *
 *
 * @param   None
 *
 *
 * @return  None
 */
void timer_task_init(void)
{
    g_timer_task_id = os_task_create(timer_task_func);
    LOG_INFO(timer_tag, "Timer task initialized, ID: %d", g_timer_task_id);
}

/*********************************************************************
 * @fn      timer_msg_post
 *
 * @brief   Post timer message to timer task
 *
 * @param   msg_type - timer message type
 * @param   param - parameter for the message
 *
 *
 * @return  None
 */
void timer_msg_post(timer_msg_t msg_type, uint32_t param)
{
    if (g_timer_task_id == 0) {
        co_printf("Error: Timer task not initialized\n");
        return;
    }

    timer_event_t *timer_evt = (timer_event_t *)os_malloc(sizeof(timer_event_t));
    if (timer_evt == NULL) {
        co_printf("Error: Failed to allocate timer event\n");
        return;
    }

    timer_evt->msg_type = msg_type;
    timer_evt->param = param;

    os_event_t evt;
    evt.event_id = 0; // Timer task uses event.msg_type instead
    evt.param_len = sizeof(timer_event_t);
    evt.param = timer_evt;
    evt.src_task_id = TASK_ID_NONE;

    os_msg_post(g_timer_task_id, &evt);
    LOG_INFO(timer_tag, "Timer message posted: %d", msg_type);
}
