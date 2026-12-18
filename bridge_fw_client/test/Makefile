CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror
OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_client_test.exe,/tmp/fr2012_client_test.exe)
UART_OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_uart_test.exe,/tmp/fr2012_uart_test.exe)
OUT8 ?= $(basename $(OUT))-q8.exe
OUT7 ?= $(basename $(OUT))-q7.exe

.PHONY: test

test: $(OUT) $(OUT8) $(OUT7) $(UART_OUT)
	"$(OUT)"
	"$(OUT8)"
	"$(OUT7)"
	"$(UART_OUT)"

$(OUT8): CFLAGS += -DWB_TX_QUEUE_SIZE=8
$(OUT7): CFLAGS += -DWB_TX_QUEUE_SIZE=7

$(UART_OUT): ../wb_uart.c ../wb_proto.c uart.c ../wb_transport.h ../wb_proto.h ../wb_board.h hal.h ch.h
	$(CC) $(CFLAGS) -I. -I.. ../wb_uart.c ../wb_proto.c uart.c -o "$(UART_OUT)"

$(OUT) $(OUT8) $(OUT7): ../wb_proto.c ../wb_session.c ../wb_host.c main.c ../wb_proto.h ../wb_session.h ../wb_transport.h ../wb_board.h hal.h action.h raw_hid.h host.h report.h quantum/keycode_config.h
	$(CC) $(CFLAGS) -DRAW_ENABLE -I. -I.. ../wb_proto.c ../wb_session.c ../wb_host.c main.c -o "$@"
