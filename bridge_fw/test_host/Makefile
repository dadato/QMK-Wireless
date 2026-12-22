# 主机端功能验证（PC 上真编译真运行）—— 仅接收器（Dongle）角色
#
#   make -C wireless/bridge_fw/test_host test   # core 用例
#
# 键盘目标与 UART 数据面（旧 AA55 帧）已整体移除；CH58x 芯片适配层同样已移除，
# 本目录只验证芯片无关的接收器逻辑：
#   port_host.c 顶替**整个** port 层 → 验证 core/（模式状态机 / HID 转发 /
#   配对窗口 / 持久化）

CC      ?= gcc

ROOT    := ..
CORE    := $(ROOT)/core
HAL     := $(ROOT)/hal

INC     := -I$(ROOT)/test_host/board -I$(CORE) -I$(HAL) -I$(ROOT)/test_host
CFLAGS  := -std=c99 -Wall -Wextra -Wno-unused-parameter -g -O1 $(INC) -DBRIDGE_TEST_AS_DONGLE=1
LDFLAGS :=

BUILD   := build

SRCS_CORE := $(wildcard $(CORE)/*.c) port_host.c main_test.c

OBJS_CORE := $(addprefix $(BUILD)/,$(addsuffix .o,$(notdir $(basename $(SRCS_CORE)))))

BIN_CORE := $(BUILD)/bridge_test

VPATH := $(CORE)

.PHONY: test test-core clean

test: test-core

test-core: $(BIN_CORE)
	./$(BIN_CORE)

$(BIN_CORE): $(OBJS_CORE)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

# 产物全部落在 build/（已被仓库根 .gitignore 的 build/ 规则忽略），
# 避免 .exe/.o 被误提交
clean:
	rm -rf build
