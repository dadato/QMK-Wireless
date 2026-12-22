# ===========================================================================
# 无线桥固件 —— 目标侧构建（GNU make）
#
# 分层解耦（换无线芯片 = 只换 port/<chip>/，app/ core/ hal/ web/ 不动）：
#
#   hal/           芯片无关硬件抽象接口（bridge_port.h）
#   core/          芯片无关业务核心（协议/会话/HID/OTA/配置/电源/模式）
#   port/<chip>/   芯片适配层（bridge_port.h 实现 + bridge_chip.h 入口 + port.mk）
#   app/           角色应用层（接收器 dongle 的板级头 + 链接脚本）
#   boot/<chip>/   常驻 BOOT 镜像（OTA 搬运 / 收包恢复）
#   web/           通用型 Web（测试 debug_web / 升级 ota_web，不区分芯片）
#
# 用法（dongle 与 module；芯片仅支持 FR2012A）：
#
#   make dongle              # 接收器（USB Dongle；debug：日志开）
#   make dongle LOG=0        # release（日志代码整体移除，量产出货）
#   make dongle CHIP=fr2012a # 芯片适配层（默认且唯一：port/fr2012a）
#   make images              # 接收器 BOOT + APP 合并整机 hex（工厂只烧一条）
#   make module              # 模组 APP（Keil，APP 基址 0x10020000）
#   make boot_module         # 模组 BOOT（Keil，基址 0x10000000，串口 v3 升级）
#   make clean
#
# 芯片相关参数（SDK 路径 / 源文件集合 / BOOT 镜像源）全部在 port/<chip>/port.mk，
# 本文件只保留与芯片无关的规则；换芯片时新增 port/<newchip>/ 即可。
#
# Keil：分别打开 keil/fr2012a/dongle/dongle.uvprojx 与 boot_dongle/boot_dongle.uvprojx，
# 为两个独立原生工程，IDE 使用同一套源码，不调用本 Makefile。
#
# 设计依据：wireless/bridge_fw/docs/bridge_impl_checklist.md §1/§2/§9/§11
# ===========================================================================

# 注意：GNU make 会保留赋值语句中 `#` 之前的所有空白，故本文件一律把注释
# 放在独立行，不写在赋值行尾（否则 TARGET/OUT/BIN 会带上尾随空格，
# 导致规则目标被拆成两个词）。
TARGET  ?= dongle
CHIP    ?= fr2012a
LOG     ?= 1
# 低功耗开关：1 = 量产默认（HAL_SLEEP=TRUE，空闲进浅睡、MODE_SLEEP 进深睡）；
# 0 = 台架/调试（不进睡，调试口随时可连）。深睡会停 CPU 时钟，调试器无法
# examine，表现为"跑起来的固件连不上调试口"→易误判为砖。调试/烧录期用 SLEEP=0。
SLEEP   ?= 1

ROOT    := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
space   := $(empty) $(empty)

rwildcard = $(foreach d,$(wildcard $1/*),$(call rwildcard,$d,$2) $(filter $2,$d))

# --------------------------- 芯片适配层 -------------------------------------
# 每颗芯片一个目录 port/<chip>/，自带 port.mk（SDK 路径 / 源文件 / BOOT 镜像源）。
# 移植到新芯片：新增 port/<newchip>/{bridge_chip.h, bridge_port.h 实现…, port.mk}。
CHIP_MK := $(ROOT)/port/$(CHIP)/port.mk
ifeq ($(wildcard $(CHIP_MK)),)
$(error 未找到芯片适配层 '$(CHIP)'：$(CHIP_MK) 不存在)
endif
include $(CHIP_MK)

# 交叉工具链前缀：FR2012A 为 Cortex-M3，使用 Arm GNU Toolchain（arm-none-eabi-）。
# port.mk 可按芯片覆盖。
CROSS     ?= arm-none-eabi-
CC        := $(CROSS)gcc
OBJCOPY   := $(CROSS)objcopy
SIZE      := $(CROSS)size

# --------------------------- 目标合法性 -------------------------------------
# GCC 构建仅处理 dongle；module 由独立 Keil 目标处理，不进入下方源码通配。
ifeq ($(filter $(TARGET),dongle),)
$(error GCC 仅支持 TARGET=dongle；模组请调用 make module，当前为 '$(TARGET)')
endif

# --------------------------- 源文件 -----------------------------------------
# 本工程自有源码（模组/接收器共用同一份；板级差异由 -Iapp/$(TARGET) 决定）
# 角色入口：默认 app/main.c（main()）；芯片若由 ROM 约定其他入口
# （如 fr2012a 的 user_main），由 port.mk 通过 CHIP_APP_MAIN 指定并从通配中排除。
CHIP_PORT_SRC := $(filter-out $(CHIP_APP_MAIN),$(wildcard $(ROOT)/port/$(CHIP)/*.c))
OUR_SRC := $(wildcard $(ROOT)/core/*.c) \
           $(CHIP_PORT_SRC) $(CHIP_APP_SRC) \
           $(if $(strip $(CHIP_APP_MAIN)),$(CHIP_APP_MAIN),$(ROOT)/app/main.c)

ALL_SRC := $(OUR_SRC) $(CHIP_SDK_SRC) $(RF24_SRC)
ALL_ASM := $(CHIP_SDK_ASM)

# 链接脚本：由 port.mk 指定（FR2012A 见 port/fr2012a/ld/app.ld，
# APP_A @0x10020000、176K；分区与 BOOT 布局见 boot/fr2012a/layout.h）。
LDSCRIPT ?=
ifeq ($(strip $(LDSCRIPT)),)
$(error chip=$(CHIP) 未在 port.mk 中指定 LDSCRIPT)
endif

# --------------------------- 编译/链接参数 ----------------------------------
ARCH    ?= -mcpu=cortex-m3 -mthumb
OPT     ?= -Os

# 芯片相关的编译宏（HAL_SLEEP / 缓冲长度 / Flash 容量等）由 port.mk 提供，
# 本文件只保留与芯片无关的部分。
CDEFS   := $(CHIP_CDEFS)
ifeq ($(LOG),0)
CDEFS   += -DBRIDGE_BOARD_LOG_ENABLE=0
endif
ifneq ($(strip $(LIB_FLASH_BASE_ADDRESSS)),)
CDEFS   += -DLIB_FLASH_BASE_ADDRESSS=$(LIB_FLASH_BASE_ADDRESSS)
endif
# 排障用：命令行追加宏（如 EXTRA_CDEFS=-DBRIDGE_WDOG_TIMEOUT_MS=0）。
# 仅 __build 直接调用时生效（dongle 递归不会透传，属排障口）。
ifneq ($(strip $(EXTRA_CDEFS)),)
CDEFS   += $(EXTRA_CDEFS)
endif

INC     := -I$(ROOT)/core -I$(ROOT)/hal -I$(ROOT)/port/$(CHIP) $(CHIP_INCS) \
           -I$(ROOT)/app/$(TARGET) \
           $(addprefix -I,$(CHIP_SDK_INCS)) $(addprefix -I,$(RF24_INCS))

WARN    ?= -Wall -Wno-unused-parameter
CFLAGS  := $(ARCH) $(OPT) $(WARN) -std=gnu99 -fmessage-length=0 -fsigned-char \
           -ffunction-sections -fdata-sections -fno-common -g3 $(CDEFS) $(INC)
ASFLAGS := $(ARCH) -x assembler-with-cpp -g3 $(INC)

# 与官方 .cproject 一致：newlib-nano + nosys（提供 _sbrk / _write 等桩函数）
SYS_LIBS ?= --specs=nano.specs --specs=nosys.specs

# --------------------------- 输出 -------------------------------------------
# 多芯片共用同一份 build/ 时会混入其他架构的 .o（例如 ARM 链接到 RISC-V 目标文件），
# 故允许 port.mk 用 CHIP_OUT_SUFFIX 给输出目录加芯片后缀（当前 fr2012a 固定加 -fr2012a）。
ifeq ($(SLEEP),0)
OUT     := $(ROOT)/build/$(TARGET)$(CHIP_OUT_SUFFIX)-nosleep
else ifeq ($(LOG),0)
OUT     := $(ROOT)/build/$(TARGET)$(CHIP_OUT_SUFFIX)-release
else
OUT     := $(ROOT)/build/$(TARGET)$(CHIP_OUT_SUFFIX)
endif
BIN     := bridge_$(TARGET)
ELF     := $(OUT)/$(BIN).elf
MAP     := $(OUT)/$(BIN).map

sanitize = $(subst :,_,$(subst /,_,$(subst $(space),_,$1)))
obj_of   = $(OUT)/$(call sanitize,$1).o

OBJS := $(foreach s,$(ALL_SRC) $(ALL_ASM),$(call obj_of,$(s)))

# ===========================================================================
# 目标
# ===========================================================================
.PHONY: all dongle module boot_module clean help __build

.DEFAULT_GOAL := all
KEIL ?= D:/Keil_v5/UV4/UV4.exe

module:
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(ROOT)/tools/build_module.ps1" -Keil "$(KEIL)"

boot_module:
	powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$(ROOT)/tools/build_boot_module.ps1" -Keil "$(KEIL)"

all: dongle

## 接收器：递归 make 以便按 TARGET 重新求值路径与输出目录
dongle:
	@$(MAKE) --no-print-directory __build TARGET=dongle CHIP=$(CHIP) LOG=$(LOG) SLEEP=$(SLEEP) \
	        SDK_ROOT=$(SDK_ROOT) SDK_DIR=$(SDK_DIR) RF24_DIR=$(RF24_DIR) \
	        LIB_FLASH_BASE_ADDRESSS=$(LIB_FLASH_BASE_ADDRESSS)

__build: $(ELF)
	@$(SIZE) $(ELF)
	@echo ""
	@echo "  target : $(TARGET)   chip=$(CHIP)   log=$(LOG)"
	@echo "  elf    : $(ELF)"
	@echo "  hex/bin: $(OUT)/$(BIN).hex  $(OUT)/$(BIN).bin"
	@echo ""

$(ELF): $(OBJS) $(LDSCRIPT) $(CHIP_SDK_LIBS) | $(OUT)
	$(CC) $(ARCH) -T$(LDSCRIPT) $(CHIP_LDFLAGS) -nostartfiles -Wl,--gc-sections \
	      -Wl,-Map=$(MAP) $(SYS_LIBS) \
	      -o $@ $(OBJS) $(CHIP_SDK_LIBS)
	$(OBJCOPY) -O ihex   $@ $(OUT)/$(BIN).hex
	$(OBJCOPY) -O binary $@ $(OUT)/$(BIN).bin

$(OUT):
	mkdir -p $(OUT)

# 每个源文件一条显式规则；对象名由绝对路径扁平化而来，不会重名
define COMPILE_RULE
$(call obj_of,$(1)): $(1) | $(OUT)
	$(CC) -c $$(CFLAGS) -o $$@ $$<
endef
define ASSEMBLE_RULE
$(call obj_of,$(1)): $(1) | $(OUT)
	$(CC) -c $$(ASFLAGS) -o $$@ $$<
endef

$(foreach s,$(ALL_SRC),$(eval $(call COMPILE_RULE,$(s))))
$(foreach s,$(ALL_ASM),$(eval $(call ASSEMBLE_RULE,$(s))))

# ===========================================================================
# 整机镜像：常驻 BOOT + APP 合并成一条 hex（工厂只烧一条）
#   BOOT      → 0x10000000 起 128K（boot/fr2012a/boot.ld）
#   APP_A     → 0x10020000 起 176K（port/fr2012a/ld/app.ld）
# 分区与升级流程见 boot/fr2012a/layout.h；BOOT 源文件/链接脚本由 port.mk 提供。
# 用法：make images   （产出 BOOT bin/hex + APP hex/bin + 合并整机 hex）
# ===========================================================================
# App 输出目录后缀（与上方 OUT 规则一致），用于定位 App hex 以合并
ifeq ($(SLEEP),0)
APP_SFX := -nosleep
else ifeq ($(LOG),0)
APP_SFX := -release
else
APP_SFX :=
endif

.PHONY: boot_dongle __boot images __images
ifeq ($(strip $(CHIP_BOOT_LD)),)
# 未启用常驻 BOOT（port.mk 未定义 CHIP_BOOT_LD）：只构建 App，不合并整机 hex
images:
	@echo ""
	@echo "  chip=$(CHIP) 未启用常驻 BOOT：仅构建 App（不做 BOOT+APP 合并）"
	@$(MAKE) --no-print-directory dongle CHIP=$(CHIP) LOG=$(LOG) SLEEP=$(SLEEP)
	@echo ""
else
BOOT_DIR := $(ROOT)/build/boot-fr2012a/$(TARGET)
BOOT_ELF := $(BOOT_DIR)/boot.elf
BOOT_SRC := $(CHIP_BOOT_DGL_SRC)
BOOT_CFLAGS := $(ARCH) $(OPT) $(WARN) -std=gnu99 -fmessage-length=0 -fsigned-char \
               -ffunction-sections -fdata-sections -fno-common -g3 \
               $(CHIP_CDEFS) -DBRIDGE_FR_BOOT_BUILD \
               -I$(ROOT)/port/fr2012a/board/$(TARGET) $(CHIP_BOOT_INCS)

boot_dongle:
	@$(MAKE) --no-print-directory __boot TARGET=dongle CHIP=$(CHIP) LOG=$(LOG) SLEEP=$(SLEEP)

__boot: $(BOOT_ELF)
	@$(SIZE) $(BOOT_ELF)

$(BOOT_ELF): $(BOOT_SRC) $(CHIP_BOOT_LD) $(CHIP_BOOT_LIB) | $(BOOT_DIR)
	$(CC) $(BOOT_CFLAGS) -T$(CHIP_BOOT_LD) $(CHIP_LDFLAGS) $(CHIP_BOOT_LDFLAGS) -nostartfiles \
	      -Wl,--gc-sections -Wl,-Map=$(BOOT_DIR)/boot.map $(SYS_LIBS) \
	      -o $@ $(BOOT_SRC) $(CHIP_BOOT_LIB)
	$(OBJCOPY) -O binary $@ $(BOOT_DIR)/boot.bin
	$(OBJCOPY) -O ihex   $@ $(BOOT_DIR)/boot.hex

images: boot_dongle
	@$(MAKE) --no-print-directory dongle CHIP=$(CHIP) LOG=$(LOG) SLEEP=$(SLEEP)
	@$(MAKE) --no-print-directory __images TARGET=dongle CHIP=$(CHIP) LOG=$(LOG) SLEEP=$(SLEEP)

__images: $(BOOT_ELF) $(ELF)
	$(OBJCOPY) -O binary --gap-fill 0xff --pad-to 0x10020000 $(BOOT_ELF) $(BOOT_DIR)/full.bin
	@cat $(OUT)/$(BIN).bin >> $(BOOT_DIR)/full.bin
	$(OBJCOPY) -I binary -O ihex --change-addresses 0x10000000 $(BOOT_DIR)/full.bin $(BOOT_DIR)/full.hex
	@echo ""
	@echo "  FR2012A $(TARGET):"
	@echo "    boot : $(BOOT_DIR)/boot.bin   → 0x10000000"
	@echo "    app  : $(OUT)/$(BIN).hex     → 0x10020000（自带地址）"
	@echo "    工厂整机烧录（一条 hex）：$(BOOT_DIR)/full.hex"
	@echo ""

$(BOOT_DIR):
	mkdir -p $(BOOT_DIR)
endif

clean:
	rm -rf $(ROOT)/build

help:
	@echo "make module [KEIL=<UV4.exe>]  # FR2012A 模组，Keil ARMCC5"
	@echo "make dongle [CHIP=fr2012a] [LOG=0|1] [SLEEP=0|1] [FR_ROOT=<FR8000U SDK 目录>]"
	@echo "make images        # 常驻 BOOT@0x10000000 + APP@0x10020000 + 合并整机 hex"
