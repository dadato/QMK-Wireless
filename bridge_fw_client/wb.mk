# 三模无线客户端库构建片段（QMK 键盘 rules.mk 只需一行 include）
#
#   include bridge_fw_client/wb.mk
#
# 通过 WB_MODULE 选编译期唯一的模组驱动；键盘业务代码不需要感知模组型号。
# 例：WB_MODULE = fr2012（默认，FR2012 指令集）

WB_MODULE ?= fr2012

WB_DIR := $(patsubst %/,%,$(dir $(lastword $(MAKEFILE_LIST))))

WB_SRC := \
    $(WB_DIR)/src/proto/wb_frame.c \
    $(WB_DIR)/src/board/wb_board.c \
    $(WB_DIR)/src/transport/wb_uart.c \
    $(WB_DIR)/src/core/wb_session.c \
    $(WB_DIR)/src/core/wb_host.c \
    $(WB_DIR)/src/app/wb_keycodes.c \
    $(WB_DIR)/src/app/wb_kbd.c

ifeq ($(WB_MODULE),fr2012)
WB_SRC += \
    $(WB_DIR)/src/module/fr2012/wb_fr2012_cmd.c \
    $(WB_DIR)/src/module/fr2012/wb_fr2012_rx.c \
    $(WB_DIR)/src/module/fr2012/wb_fr2012_drv.c
WB_DEFS := -DWB_MODULE_FR2012=1
else
$(error 未知的 WB_MODULE=$(WB_MODULE)，请在 src/module/ 下先实现对应驱动)
endif

SRC += $(WB_SRC)

CFLAGS += \
    -I$(WB_DIR)/include \
    -I$(WB_DIR)/src/app \
    -I$(WB_DIR)/src/core \
    -I$(WB_DIR)/src/module \
    -I$(WB_DIR)/src/module/$(WB_MODULE) \
    -I$(WB_DIR)/src/proto \
    -I$(WB_DIR)/src/transport \
    -I$(WB_DIR)/src/board
