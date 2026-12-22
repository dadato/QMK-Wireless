#ifndef _USER_TASK_H
#define _USER_TASK_H

enum user_event_t {
    USER_EVT_AT_COMMAND,
    USER_EVT_BUTTON,
    USER_EVT_USB_IN,
    USER_EVT_USB_OUT,
};

extern uint16_t user_task_id;
extern uint8_t mouse_send_trg;
void user_task_init(void);
void user_loop_handle(void);


#endif  // _USER_TASK_H

