#ifndef V2_DEBUG_H
#define V2_DEBUG_H

/*
 * RF V2 固件的编译期调试开关。
 *
 * 在 Keil 的 C/C++ → Define 里使能：
 *   RF_V2_DEBUG_PRINT      Info 级：只打状态迁移。
 *                          常规调试期可以一直开着，每个事件几行。
 *   RF_V2_DEBUG_TRACE      追加逐帧细节：每次 UART 收发、每次 STATUS 上报
 *                          （5 次/秒）、每次充电脚采样和每次 ADC 采样。
 *                          控制台会被刷屏 —— 只在追某个具体问题时才开。
 *   RF_V2_DEBUG_RX_BYTES   每收到一个字节打一行。纯诊断用。
 *
 * 也可以用 RF_V2_DEBUG_LEVEL=1..4 显式指定级别；不指定时跟随
 * RF_V2_DEBUG_TRACE（定义了就是 4，否则 3）。
 *
 * 每个调用点都自带完整格式串和 CRLF，所以关闭调试的版本里
 * 这些宏就是纯空宏，不需要任何日志缓冲或辅助函数。
 */

#define V2_DEBUG_LEVEL_ERROR 1u
#define V2_DEBUG_LEVEL_WARN  2u
#define V2_DEBUG_LEVEL_INFO  3u
#define V2_DEBUG_LEVEL_TRACE 4u

#ifndef RF_V2_DEBUG_LEVEL
#if defined(RF_V2_DEBUG_TRACE)
#define RF_V2_DEBUG_LEVEL V2_DEBUG_LEVEL_TRACE
#else
#define RF_V2_DEBUG_LEVEL V2_DEBUG_LEVEL_INFO
#endif
#endif

#if defined(RF_V2_DEBUG_PRINT)
#include "co_printf.h"

#if (RF_V2_DEBUG_LEVEL >= V2_DEBUG_LEVEL_ERROR)
#define RF_V2_DBG_E(...) co_printf(__VA_ARGS__)
#else
#define RF_V2_DBG_E(...) ((void)0)
#endif

#if (RF_V2_DEBUG_LEVEL >= V2_DEBUG_LEVEL_WARN)
#define RF_V2_DBG_W(...) co_printf(__VA_ARGS__)
#else
#define RF_V2_DBG_W(...) ((void)0)
#endif

#if (RF_V2_DEBUG_LEVEL >= V2_DEBUG_LEVEL_INFO)
#define RF_V2_DBG_I(...) co_printf(__VA_ARGS__)
#else
#define RF_V2_DBG_I(...) ((void)0)
#endif

#if (RF_V2_DEBUG_LEVEL >= V2_DEBUG_LEVEL_TRACE)
#define RF_V2_DBG_T(...) co_printf(__VA_ARGS__)
#else
#define RF_V2_DBG_T(...) ((void)0)
#endif

/*
 * 逐字节接收追踪要单独一个开关：查帧同步/重同步问题时它极有价值，
 * 但 HID 数据流会把控制台刷爆。
 * 在 Keil 的 Define 列表里加 RF_V2_DEBUG_RX_BYTES 打开。
 */
#if defined(RF_V2_DEBUG_RX_BYTES)
#define RF_V2_DBG_RX_BYTE(...) co_printf(__VA_ARGS__)
#else
#define RF_V2_DBG_RX_BYTE(...) ((void)0)
#endif

#else

#define RF_V2_DBG_E(...) ((void)0)
#define RF_V2_DBG_W(...) ((void)0)
#define RF_V2_DBG_I(...) ((void)0)
#define RF_V2_DBG_T(...) ((void)0)
#define RF_V2_DBG_RX_BYTE(...) ((void)0)

#endif

#endif /* V2_DEBUG_H（头文件结束哨兵） */
