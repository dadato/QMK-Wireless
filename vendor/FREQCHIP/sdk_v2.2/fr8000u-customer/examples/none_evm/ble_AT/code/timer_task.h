#ifndef _TIMER_TASK_H_
#define _TIMER_TASK_H_

#include <stdint.h>

// Timer message types
typedef enum {
    TIMER_MSG_EXIT_TRANSPARENT_STOP,    // Stop exit transparent mode timer
    TIMER_MSG_EXIT_TRANSPARENT_START,   // Start exit transparent mode timer
} timer_msg_t;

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
void timer_task_init(void);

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
void timer_msg_post(timer_msg_t msg_type, uint32_t param);

#endif // _TIMER_TASK_H_
