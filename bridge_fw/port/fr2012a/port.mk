# ===========================================================================
# FR2012A（FreqChip FR800x，Cortex-M3）芯片适配层构建描述
#
# 由顶层 Makefile 在定义 ROOT / space / rwildcard 之后 include。
# 与其他芯片一样，本文件是移植时需要新增的唯一构建文件。
#
# 工具链：arm-none-eabi-（Arm GNU Toolchain，本机默认装在
#   C:\ChibiStudio\tools\GNU Tools ARM Embedded\11.3 2022.08\bin）
#   命令行覆盖示例：make keyboard CHIP=fr2012a CROSS=/d/gcc-arm/bin/arm-none-eabi-
#
# 厂商 SDK 目录（可覆盖）：wireless/vendor/FREQCHIP/sdk_v2.2/fr8000u-customer
#   components/driver            外设驱动 + USB 栈（driver_pmu/gpio/uart_ex/flash、
#                                usb_core/usb_dev/usb_hid），随工程编译
#   components/ble/library       libfr800x_stack.a + syscall_gcc.txt（符号地址表）
#   components/ble/profiles      GATT profile 头文件；HID 实现编译本端口自有副本
#   components/toolchain/gcc     启动向量 boot_vectors.c
#   components/modules/...       co_log 与 OS/平台头文件
FR_ROOT ?= $(ROOT)/../vendor/FREQCHIP/sdk_v2.2/fr8000u-customer
FR_COMP := $(FR_ROOT)/components

# --------------------------- 工具链 / 编译参数 ------------------------------
CROSS     := arm-none-eabi-
ARCH      := -mcpu=cortex-m3 -mthumb
SYS_LIBS  := --specs=nano.specs --specs=nosys.specs

# 闭源库要求链接其符号地址表（第二个 -T）
CHIP_LDFLAGS := -T$(FR_COMP)/ble/library/syscall_gcc.txt

# 应用占用 0x10020000 起的 176KB，前 128KB 为独立 BOOT；
# 暂存区为偏移 0x4C000 起的 176KB，元数据备份/主副本位于 0x78000/0x79000；
# NV / MAC / BLE 绑定区在其后 0x7A000 / 0x7B000 / 0x7D000~0x7F000。
# FLASH_CAPACITY 描述物理芯片容量，不扩大 APP 链接区，修改分区需同步 layout.h。
CHIP_CDEFS   := -DFLASH_CAPACITY=0x00080000

# 角色入口：厂商 ROM 的 main() 调用 user_main()，故不用 app/main.c
CHIP_APP_MAIN := $(ROOT)/port/fr2012a/bridge_fr2012a_boot.c
CHIP_APP_SRC := $(ROOT)/boot/fr2012a/boot_common.c

# 板级头：本芯片把 keyboard/dongle 的 bridge_board.h 放在 port/fr2012a/board/ 下，
# 必须排在 -Iapp/$(TARGET) 之前，避免误用 CH58x 的同名板级头。
CHIP_INCS := -I$(ROOT)/port/fr2012a/board/$(TARGET) -I$(ROOT)/boot/fr2012a

# 输出目录后缀：与 ch58x 的 build/<target>/ 分开，避免不同架构目标文件混用
CHIP_OUT_SUFFIX := -fr2012a

# --------------------------- 链接脚本 ---------------------------------------
LDSCRIPT := $(ROOT)/port/fr2012a/ld/app.ld

# --------------------------- 厂商源码集合 -----------------------------------
# 与 SDK v2.2 的 GCC 示例一致：外设驱动（含 Flash/UART）与 USB 栈都随工程编译，
# 协议栈实现才在 libfr800x_stack.a 中。
CHIP_SDK_SRC := $(FR_COMP)/driver/driver_pmu.c \
                $(FR_COMP)/driver/driver_gpio.c \
                $(FR_COMP)/driver/driver_uart_ex.c \
                $(FR_COMP)/driver/driver_flash.c \
                $(FR_COMP)/modules/common/src/co_log.c \
                $(FR_COMP)/toolchain/gcc/boot_vectors.c

# 角色相关
ifeq ($(TARGET),dongle)
# 接收器：SDK 的 USB 设备栈 + 本工程的复合 HID 描述符实现
CHIP_SDK_SRC += $(FR_COMP)/driver/usb_core.c \
                $(FR_COMP)/driver/usb_dev.c \
                $(ROOT)/port/fr2012a/usb/usb_hid_user.c
else
# 模组：本端口 HOGP HID 服务（键盘 / LED / 消费者 / 鼠标 / 系统报表）
CHIP_SDK_SRC += $(ROOT)/port/fr2012a/hid/hid_service.c
endif

CHIP_SDK_LIBS := $(FR_COMP)/ble/library/libfr800x_stack.a

CHIP_SDK_INCS := $(FR_COMP)/driver/include \
                 $(FR_COMP)/driver/drv_common \
                 $(FR_COMP)/modules/platform/include \
                 $(FR_COMP)/modules/platform/include/cmsis \
                 $(FR_COMP)/modules/common/include \
                 $(FR_COMP)/modules/sys/include \
                 $(FR_COMP)/modules/os/include \
                 $(FR_COMP)/ble/include \
                 $(FR_COMP)/ble/include/gap \
                 $(FR_COMP)/ble/include/gatt \
                 $(FR_COMP)/ble/include/mesh \
                 $(FR_COMP)/ble/profiles/ble_hid \
                 $(ROOT)/port/fr2012a/usb \
                 $(ROOT)/port/fr2012a/hid

# SDK 必需头、源及 GNU 专用库/ROM 符号表由顶层在解析阶段统一检查。
CHIP_REQUIRED_DIRS := $(FR_ROOT) $(FR_COMP) $(CHIP_SDK_INCS)
CHIP_REQUIRED_FILES := $(CHIP_SDK_SRC) $(CHIP_SDK_LIBS) \
                       $(FR_COMP)/ble/library/syscall_gcc.txt \
                       $(addprefix $(FR_COMP)/driver/include/,driver_system.h driver_pmu.h driver_gpio.h driver_uart.h driver_uart_ex.h driver_flash.h driver_wdt.h usb_core.h usb_dev.h) \
                       $(FR_COMP)/modules/platform/include/plf.h \
                       $(FR_COMP)/modules/platform/include/jump_table.h \
                       $(FR_COMP)/modules/platform/include/cmsis/core_cm3.h \
                       $(FR_COMP)/modules/common/include/co_log.h \
                       $(FR_COMP)/modules/sys/include/sys_utils.h \
                       $(addprefix $(FR_COMP)/modules/os/include/,os_timer.h os_task.h os_mem.h) \
                       $(FR_COMP)/ble/include/ble_stack.h \
                       $(FR_COMP)/ble/include/gap/gap_api.h \
                       $(addprefix $(FR_COMP)/ble/include/gatt/,gatt_api.h gatt_sig_uuid.h)
CHIP_DEPENDENCY_HINT := 请安装完整 FR800x SDK v2.2（含 GNU 库），或设置 FR_ROOT=<fr8000u-customer 目录>

# 独立 BOOT：不编译 APP 入口、业务 core 或 BLE HID 服务。
# wrap 两个 SDK host/profile 初始化符号，避免 BOOT 拉入不需要的 BLE host 逻辑；
# 仍保留 ROM 符号表和启动库，不能用 APP 的入口或链接脚本替代。
# USB BOOT 与 APP 共用描述符源，接收入口由编译条件选择，旧 usb_hid_ota 不在源集。
CHIP_BOOT_LD := $(ROOT)/boot/fr2012a/boot.ld
CHIP_BOOT_ASM :=
CHIP_BOOT_LIB := $(CHIP_SDK_LIBS)
CHIP_BOOT_LDFLAGS := -Wl,--wrap=rwble_hl_init_imp,--wrap=prf_itf_get_imp
CHIP_BOOT_KBD_SRC := $(ROOT)/boot/fr2012a/boot_main.c \
                     $(ROOT)/boot/fr2012a/boot_common.c \
                     $(ROOT)/core/bridge_crc16.c \
                     $(FR_COMP)/driver/driver_pmu.c \
                     $(FR_COMP)/driver/driver_gpio.c \
                     $(FR_COMP)/driver/driver_uart_ex.c \
                     $(FR_COMP)/driver/driver_flash.c \
                     $(FR_COMP)/modules/common/src/co_log.c \
                     $(FR_COMP)/toolchain/gcc/boot_vectors.c
CHIP_BOOT_DGL_SRC := $(CHIP_BOOT_KBD_SRC) \
                     $(FR_COMP)/driver/usb_core.c \
                     $(FR_COMP)/driver/usb_dev.c \
                     $(ROOT)/port/fr2012a/usb/usb_hid_user.c
CHIP_BOOT_INCS := -I$(ROOT)/boot/fr2012a -I$(ROOT)/core -I$(ROOT)/port/fr2012a \
                  $(addprefix -I,$(CHIP_SDK_INCS))
CHIP_REQUIRED_FILES += $(CHIP_BOOT_KBD_SRC) $(CHIP_BOOT_DGL_SRC) $(CHIP_BOOT_LD)
