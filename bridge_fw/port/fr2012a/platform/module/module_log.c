#include <stdarg.h>
#include <stdio.h>

#include "co_log.h"
#include "driver_system.h"
#include "driver_pmu.h"
#include "driver_uart_ex.h"
#include "os_timer.h"
#include "gap_api.h"
#include "gatt_api.h"

static UART_HandleTypeDef log_uart;

static int log_putc(int ch, FILE *stream)
{
    uint8_t byte = (uint8_t)ch;
    (void)stream;
    uart_transmit(&log_uart, &byte, 1);
    return ch;
}

static int log_write(int fd, char *buffer, int size)
{
    (void)fd;
    uart_transmit(&log_uart, (uint8_t *)buffer, (uint16_t)size);
    return size;
}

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

void log_printf_level(const char *level)
{
    co_printf("%s", level);
}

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
