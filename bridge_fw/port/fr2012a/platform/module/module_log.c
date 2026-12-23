/**
  ******************************************************************************
  * @file    module_log.c
  * @author  QMK-Wireless
  * @version V1.0.0
  * @date    2026-12-23
  * @brief   调试日志输出实现。
  *          把 printf 系列与 SDK 日志重定向到 UART2（PA4/PA5，921600），
  *          并统一收敛协议栈各模块的日志等级。
  ******************************************************************************
  * @attention
  *
  * 本文件属于 FR2012A 三模无线桥接固件的键盘侧模组平台层。
  * 仅限本项目内部使用。
  *
  ******************************************************************************
  */

#include <stdarg.h>
#include <stdio.h>

#include "co_log.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "os_timer.h"
#include "gap_api.h"
#include "gatt_api.h"

/* 日志串口句柄：固定使用 UART2。 */
static UART_HandleTypeDef log_uart;

/**
  * @fn      log_putc
  * @brief   printf 的字符级输出实现，逐字节写入日志串口。
  * @param   ch: 待输出字符
  * @param   stream: 标准库流对象（未使用）
  * @retval  原样返回 ch
  */
static int log_putc(int ch, FILE *stream)
{
    uint8_t byte = (uint8_t)ch;
    (void)stream;
    uart_transmit(&log_uart, &byte, 1);
    return ch;
}

/**
  * @fn      log_write
  * @brief   _write 的缓冲输出实现，整块写入日志串口。
  * @param   fd: 文件描述符（未使用）
  * @param   buffer: 待输出数据首地址
  * @param   size: 待输出字节数
  * @retval  实际请求输出的字节数
  */
static int log_write(int fd, char *buffer, int size)
{
    (void)fd;
    uart_transmit(&log_uart, (uint8_t *)buffer, (uint16_t)size);
    return size;
}

/**
  * @fn      log_init
  * @brief   初始化日志串口并把标准库输出与 SDK 日志重定向过来。
  * @param   None
  * @retval  None
  * @note    PA4/PA5 复用为 UART2（复用功能号 0x0B），波特率 921600；
  *          最后把 timer/gap/sm/bond_m/gatt 各模块日志等级全部关闭。
  */
void log_init(void)
{
    __SYSTEM_GPIO_CLK_ENABLE();
    pmu_set_pin_to_CPU(GPIO_PORT_A, (1u << GPIO_BIT_4) | (1u << GPIO_BIT_5));
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_4, 0x0B);
    system_set_port_mux(GPIO_PORT_A, GPIO_BIT_5, 0x0B);
    __SYSTEM_UART2_CLK_ENABLE();
    log_uart.UARTx = (struct_UART_t *)UART2_BASE;
    log_uart.Init.BaudRate = 921600u;
    log_uart.Init.DataLength = UART_DATA_LENGTH_8BIT;
    log_uart.Init.StopBits = UART_STOPBITS_1;
    log_uart.Init.Parity = UART_PARITY_NONE;
    log_uart.Init.FIFO_Mode = UART_FIFO_ENABLE;
    uart_init_ex(&log_uart);
    fputc_imp = log_putc;
    _write_imp = log_write;
    tim_local_log_level = LOG_LEVEL_NONE;
    gap_local_log_level = LOG_LEVEL_NONE;
    sm_local_log_level = LOG_LEVEL_NONE;
    bond_m_local_log_level = LOG_LEVEL_NONE;
    gatt_local_log_level = LOG_LEVEL_NONE;
}

/**
  * @fn      log_printf_level
  * @brief   原样输出日志等级前缀字符串。
  * @param   level: 等级字符串
  * @retval  None
  */
void log_printf_level(const char *level)
{
    co_printf("%s", level);
}

/**
  * @fn      log_printf
  * @brief   带标签的格式化日志输出，最终走 SDK 的 print()。
  * @param   tag: 标签字符串，非 NULL 时以 [tag] 形式前置
  * @param   file_name: 源文件名（未使用）
  * @param   line: 源文件行号（未使用）
  * @param   format: 格式化字符串
  * @param   ...: 格式化参数列表
  * @retval  None
  */
void log_printf(const char *tag, const char *file_name, uint32_t line,
                const char *format, ...)
{
    va_list args;
    (void)file_name;
    (void)line;
    if (tag) {
        co_printf("[%s] ", tag);
    }
    va_start(args, format);
    print(0, format, args);
    va_end(args);
}
