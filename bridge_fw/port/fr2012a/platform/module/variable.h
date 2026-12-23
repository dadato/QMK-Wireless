/**
  ******************************************************************************
  * @file    variable.h
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   键盘侧全局变量与位标志定义。
  *          声明系统状态结构体、基础整型别名、位操作联合体，
  *          以及跨模块共享的全局变量与 UDATA0 位标志宏。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#ifndef __VARIALBE_H__
#define __VARIALBE_H__


#include <stdint.h>
#include <stdbool.h>
#include "config.h"

/* RF 动作指示 */
/**
  * @brief  RF 动作请求类型。
  * @note   RF_ACTION_RECONNECT 表示需要回连（huilian），
  *         RF_ACTION_PAIRING 表示需要配对（pairing）。
  */
typedef enum {
    RF_ACTION_NONE,        // 无动作
    RF_ACTION_RECONNECT,   // 需要回连（huilian）
    RF_ACTION_PAIRING      // 需要配对（pairing）
} RF_Action_t;

/**
  * @brief  系统运行状态汇总。
  * @note   汇总工作模式、当前 BLE/Dongle 通道、连接与 LED 状态、
  *         电池信息、各通道绑定索引，以及 Flash 保存／复位请求标志。
  */
typedef struct {
    uint8_t work_mode;            // BLE_MODE / DONGLE_MODE / USB_MODE
    uint8_t ble_channel;          // 当前BLE通道索引 (0~2)
    uint8_t dongle_channel;       // 当前Dongle通道 (保留)
    uint8_t connect_status;       // STA_Disconnect / STA_Huilian / STA_Pairing / STA_Connect
    uint8_t led_status;           // 键盘LED状态（位掩码）
    uint16_t battery_mv;          // 电池电压 (mV)
    uint8_t battery_percent;      // 电量百分比 0~100
    bool is_charging;
    bool is_full;
    bool is_offline;              // 用于Dongle模式下判断设备是否在线

    uint8_t idx_tab[6];           // 存储各通道的绑定索引
    bool need_save_idx;           // 需要保存索引到Flash
    bool need_reset;              // 需要复位MCU
	
	RF_Action_t rf_action;      // 新增：RF 动作指示
} SystemState_t;

/* 全局系统状态实例，各模块共享读写。 */
extern SystemState_t g_sys;
/**
  * @brief  整型宽度别名宏组。
  * @note   仅为兼容旧代码保留，新代码建议直接使用 <stdint.h> 的定宽类型。
  */
/******************************************************************************/
#define  S8     signed char
#define  S16    signed short int 
#define  S32    signed int 
#define  S64    signed __INT64

#define  U8  		unsigned          char 
#define  U16    unsigned short     int 
#define  U32    unsigned           int 
#define  U64    unsigned       __INT64

/******************************************************************************/
/**
  * @brief  32 位数据与按字／字节／位访问的联合体。
  * @note   用于以不同粒度访问同一份存储，位域成员 bit0~bit31 供 UDATA0 位标志使用。
  */
typedef union {		
	U32	dword;
    //
	struct{
		U16 word0;
		U16 word1;
	}word;
	//	
	struct{		
		U8	byte0;
		U8	byte1;
		U8	byte2;	
		U8	byte3;
	}byte;
	//
	struct{
		U8 bit0	: 1;
		U8 bit1	: 1;
		U8 bit2	: 1;
		U8 bit3	: 1;
		U8 bit4	: 1;
		U8 bit5	: 1;
		U8 bit6	: 1;
		U8 bit7	: 1;	
		//
		U8 bit8	: 1;
		U8 bit9	: 1;
		U8 bit10	: 1;
		U8 bit11	: 1;
		U8 bit12	: 1;
		U8 bit13	: 1;
		U8 bit14	: 1;
		U8 bit15	: 1;	
    //
		U8 bit16	: 1;
		U8 bit17	: 1;
		U8 bit18	: 1;
		U8 bit19	: 1;
		U8 bit20	: 1;
		U8 bit21	: 1;
		U8 bit22	: 1;
		U8 bit23	: 1;	
    //
		U8 bit24	: 1;
		U8 bit25	: 1;
		U8 bit26	: 1;
		U8 bit27	: 1;
		U8 bit28	: 1;
		U8 bit29	: 1;
		U8 bit30	: 1;
		U8 bit31	: 1;		
	}bit;
	
}T_UNION;


/******************************************************************************/
/* UDATA0：位标志的物理载体，配合文件末尾的 f_xxx 宏使用。 */
extern T_UNION   UDATA0;
/* ------------------------------ 跨模块共享的全局变量 ------------------------------ */
/******************************************************************************/
extern volatile U8 UART_RX_FLAG;
extern volatile U8 UART_TX_FLAG;
extern volatile U8 ReceiveDataCMD;
extern volatile U8 ReceiveDataChecksum;
extern volatile U8 rf_idx;
extern volatile U8 idx_index;
extern volatile U16 VbatVoltage;
extern  U8 idx_tab[6];
extern  U8 TXbuf[68*2];
/* Bytes of one message received from the PC side in 2.4G (dongle) mode. */
#define PC_MESSAGE_BYTES 68u

extern  U8 Checkbuf[50];
extern  U8 ValidRxbuf[50];
/* Staging area for the 68-byte message received from the PC (two slots: the one
   being filled and the one being drained).  Named for its direction: data comes
   FROM the PC. */
extern  U8 g_pc_message_buffer[PC_MESSAGE_BYTES*2];
/* Number of bytes already staged in g_pc_message_buffer (0 or one message, i.e.
   a byte count - not a slot index - hence the name). */
extern  volatile U32 g_pc_message_bytes;
extern  U8 NotConnRecData[100];
extern  U32 NotConnRecData_cnt;
extern volatile U8 Connect_Status;
extern volatile U32 u32_NeedtoSendAgainDelay;
extern volatile U32 ADC_Value;
extern volatile U8 BaifenBi;
extern volatile U8 LedStatus;
extern volatile U8 LedPre;
extern volatile U8 WorkModePre;
extern volatile U8 idx_IndexPre;
extern volatile U8 ConnectStatusPre;
extern uint8_t WordMode;
extern volatile bool flag_send_status;
extern uint16_t status_timer;
/******************************************************************************/

/* Bit flags below live in UDATA0.  f_saveidx / f_BLE_Huilian / f_BLE_Pair used
   to sit on bit0..bit2 but had no reader left once pairing and reconnection moved
   into link_controller's link_intent, so they were removed.  The union container
   itself must stay: the remaining flags below still alias its bits. */
#define f_24G_Huilian 					  UDATA0.bit.bit3
#define f_24G_Pair 					  UDATA0.bit.bit4
#define f_ChargeIn 					  UDATA0.bit.bit5
#define f_ChargeStatusChange 					  UDATA0.bit.bit6
#define f_VBATFull 					  UDATA0.bit.bit7
#define f_PCSendData 					  UDATA0.bit.bit8
#define f_USBMCUIsReady 					  UDATA0.bit.bit9
#define f_senddata 					  UDATA0.bit.bit10
#define f_NeedToResetMCU 					  UDATA0.bit.bit11
#define f_OffLine 					  UDATA0.bit.bit12











#endif





