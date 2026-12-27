CC = gcc
CFLAGS = -std=c11 -Wall -Wextra -Werror

# 分层源码根：include/ 对外 API，src/ 下按层放置
ROOT ?= ..
SRC   = $(ROOT)/src
INC   = -I. -Istubs -I$(ROOT)/include \
        -I$(SRC)/app -I$(SRC)/core -I$(SRC)/module -I$(SRC)/module/fr2012 \
        -I$(SRC)/proto -I$(SRC)/transport -I$(SRC)/board -I$(SRC)/qmk

OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_client_test.exe,/tmp/fr2012_client_test.exe)
UART_OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_uart_test.exe,/tmp/fr2012_uart_test.exe)
KBD_OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_kbd_test.exe,/tmp/fr2012_kbd_test.exe)
MOCK_OUT ?= $(if $(TEMP),$(subst \,/,$(TEMP))/fr2012_mock_test.exe,/tmp/fr2012_mock_test.exe)
OUT8 ?= $(basename $(OUT))-q8.exe
OUT7 ?= $(basename $(OUT))-q7.exe

PROTO_SRC  = $(SRC)/proto/wb_frame.c
BOARD_SRC  = $(SRC)/board/wb_board.c
MODULE_SRC = $(SRC)/module/fr2012/wb_fr2012_cmd.c $(SRC)/module/fr2012/wb_fr2012_rx.c $(SRC)/module/fr2012/wb_fr2012_drv.c
CORE_SRC   = $(PROTO_SRC) $(BOARD_SRC) $(MODULE_SRC) $(SRC)/core/wb_session.c $(SRC)/core/wb_host.c
KBD_SRC    = $(CORE_SRC) $(SRC)/app/wb_kbd.c $(SRC)/app/wb_keycodes.c
MOCK_SRC   = $(PROTO_SRC) $(BOARD_SRC) $(SRC)/core/wb_session.c $(SRC)/core/wb_host.c \
             $(SRC)/app/wb_kbd.c $(SRC)/app/wb_keycodes.c mock_module.c
HDRS       = $(wildcard $(ROOT)/include/*.h) $(wildcard $(SRC)/*/*.h) $(wildcard $(SRC)/*/*/*.h)

.PHONY: test

test: $(OUT) $(OUT8) $(OUT7) $(UART_OUT) $(KBD_OUT) $(MOCK_OUT)
	"$(OUT)"
	"$(OUT8)"
	"$(OUT7)"
	"$(UART_OUT)"
	"$(KBD_OUT)"
	"$(MOCK_OUT)"

$(OUT8): CFLAGS += -DWB_TX_QUEUE_SIZE=8
$(OUT7): CFLAGS += -DWB_TX_QUEUE_SIZE=7

$(UART_OUT): $(SRC)/transport/wb_uart.c $(PROTO_SRC) $(BOARD_SRC) uart.c $(HDRS)
	$(CC) $(CFLAGS) $(INC) $(SRC)/transport/wb_uart.c $(PROTO_SRC) $(BOARD_SRC) uart.c -o "$(UART_OUT)"

$(OUT) $(OUT8) $(OUT7): $(CORE_SRC) main.c $(HDRS)
	$(CC) $(CFLAGS) $(INC) -DRAW_ENABLE $(CORE_SRC) main.c -o "$@"

$(KBD_OUT): $(KBD_SRC) wb_kbd_test.c $(HDRS)
	$(CC) $(CFLAGS) $(INC) -DRAW_ENABLE $(KBD_SRC) wb_kbd_test.c -o "$(KBD_OUT)"

$(MOCK_OUT): $(MOCK_SRC) mock_test.c $(HDRS)
	$(CC) $(CFLAGS) $(INC) -DRAW_ENABLE $(MOCK_SRC) mock_test.c -o "$(MOCK_OUT)"
