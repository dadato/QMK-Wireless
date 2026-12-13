# QMK-Wireless

面向 QMK 键盘的**无线桥（Wireless Bridge）固件**：以 CH582F / FR2012A 作为无线协处理器，通过 UART 接收主控（如 SK32F077）的 HID 报文，经 **BLE / 2.4G** 转发给主机；配套 USB 接收器（Dongle）、主控侧客户端库与浏览器调试/OTA 工具。

## 功能

- 键盘侧模组与 USB Dongle 共用同一套 `core/` 协议栈
- BLE / 2.4G 建链、配对与多主机切换，HID 键盘、Consumer、NKRO 报文转发
- 连接状态、HID LED、电量事件上报；1000 ms 心跳与断链检测
- 常驻 BOOT + 暂存区升级；CH58x 配套 Web 升级页，FR2012A 恢复 BOOT 使用原始桥协议
- 可配置的空闲/深睡低功耗策略
- 芯片无关分层：换无线芯片只需新增 `port/<chip>/`

## 支持芯片

| 芯片 | 内核 | 适配层 | 工具链 |
|---|---|---|---|
| CH582F / CH583 | RISC-V | `bridge_fw/port/ch58x` | `riscv-wch-elf-`（MounRiver / WCH GCC） |
| FR2012A（FR800x） | Cortex-M3 | `bridge_fw/port/fr2012a` | `arm-none-eabi-`（Arm GNU Toolchain） |

两个适配层均支持键盘侧模组与 USB Dongle 两种角色；无线通路目前 CH58x 提供 BLE + 2.4G，FR2012A 提供 BLE。

## 目录结构

```text
bridge_fw/
  hal/            芯片无关硬件抽象接口（bridge_port.h）
  core/           协议 / 会话 / HID / OTA / 配置 / 电源 / 模式
  port/<chip>/    芯片适配层（SDK 路径、源文件集合、BOOT 镜像）
  app/            keyboard（模组）与 dongle（接收器）板级定义与链接脚本
  boot/<chip>/    常驻 BOOT（OTA 搬运 / 收包恢复）
  docs/           功能规格、协议、引脚与时序文档
  tools/          sk32sim 协议模拟器、bench、日志
  test_host/      主机侧单元测试桩
  web/debug       Web 调试控制台
  web/ota         Web OTA 升级页
bridge_fw_client/ 主控侧（SK32 / QMK）客户端库：帧编解码、会话、键码映射
reference/        三模键盘方案参考
vendor/           厂商 SDK 与参考物料（默认不入库）
```

## 最小可编译清单

**克隆不等于依赖齐全**：本仓库包含桥固件、主控客户端、恢复 BOOT 与工程文件；FR800x 厂商 SDK 不随 Git 分发，CH58x SDK 需要初始化子模块。

| 目标 | 必须自行准备 | 构建入口 | 当前核验 |
|---|---|---|---|
| CH58x keyboard / dongle / BOOT | 固定版本 `openwch/ch583` 子模块、WCH RISC-V GCC、GNU make 与 POSIX 工具 | `make images CHIP=ch58x` | 本次只核验前置检查；本机子模块未初始化，未重编 |
| FR2012A keyboard / dongle / BOOT（GNU） | 完整 FR800x SDK v2.2、Arm GNU Toolchain、GNU make 与 POSIX 工具 | `make images CHIP=fr2012a` | 两角色 APP、BOOT、整机镜像编译链接通过 |
| FR2012A keyboard / dongle / BOOT（Keil） | 同一 SDK 的 ARMCC 库、Keil MDK ARM Compiler 5.06 | 下述四个独立 `.uvprojx` | 四工程原生 Rebuild 通过（0 errors，有 SDK 警告） |

GNU 构建需 `gcc`、`objcopy`、`size` 对应交叉工具位于 PATH；镜像合并还需 `dd/tr/cat` 等 POSIX 工具。Windows 推荐 MSYS2 / QMK MSYS，不能仅在没有 POSIX 工具的 PowerShell 中调用 make。Python 3 用于辅助工具与主机侧测试，不是 C 固件链接依赖。

构建会先检查 SDK 关键目录、头文件、源码、预编译库、启动文件和交叉工具，缺失时在编译前报错；`make help`、`make clean` 不要求这些依赖。CH58x 从 **本仓库根** 执行 `git submodule update --init --recursive`。FR2012A 需从厂商合法取得 SDK v2.2，放到 `vendor/FREQCHIP/sdk_v2.2/fr8000u-customer`，且至少包含 `components/driver`、`components/modules`、`components/ble/library`。GNU 使用 `libfr800x_stack.a + syscall_gcc.txt`，Keil 使用 `fr8000_stack.lib + syscall.txt`，不可互换。

## 快速开始

```bash
git submodule update --init          # 拉取 openwch/ch583 SDK

cd bridge_fw
make keyboard                        # 键盘侧模组（默认 CHIP=ch58x，日志开启）
make dongle                          # USB 接收器
make both                            # 两个目标
make keyboard LOG=0 SLEEP=1          # 量产：移除日志代码、允许休眠
make images                          # BOOT + APP 合并为整机 hex
make keyboard CHIP=fr2012a           # FR2012A APP（不含 BOOT，不可作为首次整机烧录）
make images CHIP=fr2012a             # FR2012A 两角色 BOOT + APP + 整机 HEX/BIN
```

常用参数：`TARGET=keyboard|dongle`、`CHIP=ch58x|fr2012a`、`LOG=0|1`、`SLEEP=0|1`（`SLEEP=0` 用于台架调试，避免休眠停 CPU 时钟后调试口失联）。

产物位置：

- 单镜像：`build/{keyboard,dongle}/bridge_*.hex`
- `LOG=0`：`build/{keyboard,dongle}-release/`
- `SLEEP=0`：`build/{keyboard,dongle}-nosleep/`
- 整机合并：`build/boot/bridge_keyboard_full.hex`、`build/boot/bridge_dongle_full.hex`

FR2012A APP 输出目录带 `-fr2012a` 芯片后缀；GNU BOOT 与整机输出分别位于 `build/boot-fr2012a/{keyboard,dongle}/boot.{elf,hex,bin}`、`full.{hex,bin}`。外置 SDK 可用 `FR_ROOT=/path/to/fr8000u-customer` 覆盖；该参数不改变 Keil 工程内的相对 SDK 路径。

## CH582 独立 MounRiver Studio Ⅱ 工程

在 **MounRiver Studio Ⅱ** 中分别打开下列 `.wvproj`，直接使用 IDE 原生构建；不是导入 Existing Makefile，也不依赖 Eclipse `.cproject`。工具链固定为 **WCH RISC-V GCC12**（`riscv-wch-elf-`），芯片为 CH582M。

| 工程 | 用途 |
|---|---|
| [keyboard.wvproj](bridge_fw/mrs/ch58x/keyboard/keyboard.wvproj) | 键盘侧应用 |
| [dongle.wvproj](bridge_fw/mrs/ch58x/dongle/dongle.wvproj) | USB 接收器应用 |
| [boot_keyboard.wvproj](bridge_fw/mrs/ch58x/boot_keyboard/boot_keyboard.wvproj) | 键盘侧 UART 恢复 BOOT |
| [boot_dongle.wvproj](bridge_fw/mrs/ch58x/boot_dongle/boot_dongle.wvproj) | 接收器 USB HID 恢复 BOOT |

四工程通过相对链接目录共用现有源码，SDK 固定引用 `bridge_fw/port/ch58x/sdk/ch583` 子模块；打开前在仓库根执行 `git submodule update --init --recursive -- bridge_fw/port/ch58x/sdk/ch583`。不要将本地 `vendor/WCH` 参考副本当作工程依赖。产物分别输出到 `bridge_fw/build/mrs/ch58x/{keyboard,dongle,boot_keyboard,boot_dongle}/`，包含 ELF、HEX、BIN 与 MAP。

BOOT 链接于 `0x0`（8KB），APP 链接于 `0x2000`（216KB）。首次烧录必须安装同角色的 BOOT 和 APP，不能只烧 APP；工厂整机 HEX 仍用 `make images CHIP=ch58x` 合并。构建不会自动烧录；APP 调试配置默认不下载镜像，避免误擦 BOOT。下载前核对实际 WCH-Link 及擦除范围，不要对单独 APP 选择整片擦除。默认 APP 允许休眠，台架需持续使用 SDI 时在工程宏中移除 `HAL_SLEEP=TRUE` 后全量重建。

## FR2012A 独立 Keil 工程

分别打开并选择 ARM Compiler **5.06**，使用 Rebuild（不是外部 Makefile 工程）。本次实际验证版本为 5.06 update 6 build 750。

| 工程 | 用途 |
|---|---|
| [keyboard.uvprojx](bridge_fw/keil/fr2012a/keyboard/keyboard.uvprojx) | 键盘侧应用 |
| [dongle.uvprojx](bridge_fw/keil/fr2012a/dongle/dongle.uvprojx) | USB 接收器应用 |
| [boot_keyboard.uvprojx](bridge_fw/keil/fr2012a/boot_keyboard/boot_keyboard.uvprojx) | 键盘侧 UART 恢复 BOOT（UART0 PA0/PA1，921600 8N1） |
| [boot_dongle.uvprojx](bridge_fw/keil/fr2012a/boot_dongle/boot_dongle.uvprojx) | 接收器 USB HID 恢复 BOOT |

四工程分别输出 `bridge_fw/build/keil/fr2012a/{keyboard,dongle,boot_keyboard,boot_dongle}/` 中的 AXF、HEX、BIN。链接使用本地 scatter 和厂商 ARMCC 启动向量/库，构建不自动下载。必须有完整厂商 SDK；只安装 ARM Compiler 6 无法直接替代 ARMCC5 闭源库。

### 分区与首次烧录

适用 **512KB Flash** 型号（不是 256KB 型号）。Flash 基址为 `0x10000000`，下表为相对偏移。

| 区域 | 偏移 | 大小 |
|---|---|---|
| 常驻 BOOT | `0x00000` | 128KB |
| APP | `0x20000` | 176KB |
| Stage | `0x4C000` | 176KB |
| 双扇区升级记录 | `0x78000 / 0x79000` | 各 4KB |
| 配置 / MAC / BLE 绑定 | `0x7A000 / 0x7B000 / 0x7D000–0x7F000` | 保持既有位置 |

首次安装需在 Flash 起点烧 BOOT，同时在 `0x10020000` 烧同角色 APP；GNU 的 `full.hex/full.bin` 已合并，BIN 起始地址为 `0x10000000`。Keil 的 APP BIN 单独烧录起始地址是 `0x10020000`，不能当作 Flash 起点镜像。旧的无独立 BOOT FR 镜像不能沿用，迁移时建议全片擦除后重装整机；之后升级只发送重链接后的 APP BIN，不发送 BOOT 或 full BIN。不要使用厂商默认双备份 OTA 写入本布局。

正常复位由 ROM 启动常驻 BOOT，BOOT 检查升级记录并搬运 Stage，再按 FR jump table 契约交接 APP。APP 无效或收到 `CMD_ENTER_BOOT` 请求时驻留恢复。记录采用双扇区交替提交；搬运前复验 CRC，搬运中掉电可从 Stage 重做。CRC 仅用于完整性，不提供签名或身份认证。

**USB 恢复协议边界**：FR BOOT 使用 `AA 55 | LEN | CMD | SEQ | FLAGS | PAYLOAD | CRC16` 的原始桥帧，USB EP3 OUT / EP4 IN、无 Report ID、64B 报告；DATA 每次最多 52B（UART 为 60B），4B 对齐。现有 CH58x Web OTA 页使用 VIA `0xF0` 子命令，**不兼容此 FR USB BOOT**，本次未改 Web 页面；需使用匹配的原始桥协议发送端。FR 接收器应用尚未接入 Web USB OTA 通道，应用内升级接口与恢复 BOOT 不代表 Web 升级可用。

本次完成 GNU / Keil 编译、链接及镜像地址检查，**尚未进行 FR 硬件上电、UART/USB 恢复、BOOT→APP 交接或断电恢复实测**。引脚仍需对照实际板卡核对；保留厂商 ROM ISP / SWD 救援途径。

## 文档

- [协议详解](bridge_fw/docs/bridge_protocol.md)
- [功能规格](bridge_fw/docs/bridge_fw_spec.md)
- [实现清单](bridge_fw/docs/bridge_impl_checklist.md)
- [CH58x 引脚定义](bridge_fw/docs/pinmap_ch58x.md)
- [FR2012A 引脚定义](bridge_fw/docs/pinmap_fr2012a.md)

UART 帧格式：`AA 55 | LEN | CMD | SEQ | FLAGS | PAYLOAD | CRC16`，CRC-16/CCITT-FALSE；数据面波特率以所选板级定义为准（FR2012A 默认 921600 8N1）。

## 相关

- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless`）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

## 说明

个人项目，按现状提供。仓库内的厂商 SDK 与参考物料遵循其原始许可，且默认不纳入版本库；`bridge_fw/port/ch58x/sdk/ch583` 为 `openwch/ch583` 子模块。
