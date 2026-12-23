/**
  ******************************************************************************
  * @file    user_task.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   用户任务（AT 指令、按键、USB 收发事件）接口声明。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef _USER_TASK_H
#define _USER_TASK_H

/**
  * @brief  用户任务事件编号。
  * @note   由 OS 消息投递到 user_task_id 对应任务，在 user_task 主循环中分发处理。
  */
enum user_event_t {
    USER_EVT_AT_COMMAND,
    USER_EVT_BUTTON,
    USER_EVT_USB_IN,
    USER_EVT_USB_OUT,
};

/* 用户任务的消息队列 ID，任务创建后由 SDK 回填。 */
extern uint16_t user_task_id;
/* 鼠标报告发送触发标志，非 0 表示有待发送的鼠标数据。 */
extern uint8_t mouse_send_trg;

/**
  * @fn      user_task_init
  * @brief   创建并初始化用户任务，注册 OS 定时器与消息处理。
  * @param   None
  * @retval  None
  */
void user_task_init(void);

/**
  * @fn      user_loop_handle
  * @brief   用户任务主循环处理：取出消息并按事件类型分发。
  * @param   None
  * @retval  None
  */
void user_loop_handle(void);


#endif  // _USER_TASK_H

