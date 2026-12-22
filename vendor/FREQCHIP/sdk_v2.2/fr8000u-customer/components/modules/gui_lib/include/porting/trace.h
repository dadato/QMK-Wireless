#ifndef __TRACE_H
#define __TRACE_H

#include "co_log.h"
#undef LOG_LOCAL_LEVEL
#define LOG_LOCAL_LEVEL LOG_LEVEL_VERBOSE

#ifdef LOG_ENABLE
#define APP_PRINT_INFO0(fmt) do {LOG_INFO(NULL, fmt);co_printf("\r\n");}while(0)
#define APP_PRINT_INFO1(fmt, arg0) do {LOG_INFO(NULL, fmt, arg0);co_printf("\r\n");}while(0)
#define APP_PRINT_INFO2(fmt, arg0, arg1) do {LOG_INFO(NULL, fmt, arg0, arg1);co_printf("\r\n");}while(0)
#define APP_PRINT_INFO3(fmt, arg0, arg1, arg2) do {LOG_INFO(NULL, fmt, arg0, arg1, arg2);co_printf("\r\n");}while(0)
#define APP_PRINT_INFO4(fmt, arg0, arg1, arg2, arg3) do {LOG_INFO(NULL, fmt, arg0, arg1, arg2, arg3);co_printf("\r\n");}while(0)
#define APP_PRINT_WARN0(fmt) do {LOG_WARN(NULL, fmt);co_printf("\r\n");}while(0)
#define APP_PRINT_ERROR1(fmt, arg0) do {LOG_ERR(NULL, fmt, arg0);co_printf("\r\n");}while(0)

#define DBG_DIRECT(...) do {LOG_DBG(NULL, ##__VA_ARGS__);co_printf("\r\n");}while(0)
#else
#define APP_PRINT_INFO0(fmt)
#define APP_PRINT_INFO1(fmt, arg0)
#define APP_PRINT_INFO2(fmt, arg0, arg1)
#define APP_PRINT_INFO3(fmt, arg0, arg1, arg2)
#define APP_PRINT_INFO4(fmt, arg0, arg1, arg2, arg3)
#define APP_PRINT_WARN0(fmt)
#define APP_PRINT_ERROR1(fmt, arg0)

#define DBG_DIRECT(...) 
#endif

#define TRACE_STRING(data) data

#endif 	// __TRACE_H
