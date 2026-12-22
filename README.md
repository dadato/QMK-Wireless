# QMK-Wireless

面向 QMK 键盘的 **FR2012A 无线桥固件**，包含键盘侧无线模组（module）、USB 无线接收器（dongle）及主控侧客户端。当前项目只支持 **FR2012A（Cortex-M3）**；厂商 SDK 的 FR800x 符号和文件名保持原样，项目对外名称统一为 FR2012A。

## 角色与边界

- **module**：主控通过 UART 下发 HID、RAW、模式及 GPIO 配置，模组负责 BLE / 2.4G 无线链路。电量与充电策略由主控提供；键盘 USB 由主控直连，不迁入模组 USB / OTA。
- **dongle**：接收 2.4G 报文并转发到 USB HID，保留配对、绑定、状态回传及常驻 BOOT / App / 浏览器 OTA 路径。
- **client**：主控侧客户端与集成代码；模块线上协议以[当前协议说明](bridge_fw/docs/module/protocol.md)及其链接的源码为准。

## 目录结构

```text
bridge_fw/
  core/                  dongle 业务核心
    module/              module 独立业务核心：domain / infra / include
  app/module/            module 应用组装与事件分流
  hal/module/            module 硬件抽象与引脚模型
  port/fr2012a/
    platform/module/     module SDK 后端与 HAL 实现
    board/module/        module 板级配置
    ld/module.sct        module Keil 散装载布局
  keil/fr2012a/
    module/              module 原生 Keil 工程
    dongle/              dongle 原生 Keil 工程
    boot_dongle/         dongle BOOT 原生 Keil 工程
  boot/fr2012a/          dongle 常驻 BOOT 与分区定义
  docs/module/           module 整合说明与当前 UART 协议
  tools/                 构建与台架工具
  web/ota/               dongle 浏览器 OTA
bridge_fw_client/        主控侧客户端库
vendor/FREQCHIP/sdk_v2.2/fr8000u-customer/
                         统一使用的厂商 SDK v2.2
```

module 与 dongle 已整合在 `bridge_fw/`，角色代码与构建入口保持独立，不把旧 refactor 骨架混入 module 工程。SDK 全部指向上述 vendor 目录，无需另行复制或修改 vendor。

## 构建

### module：GNU make 包装 Keil，非 GCC

实测环境：Windows PowerShell、**原生 GNU Make 4.2.1**（`D:\MounRiver\MounRiver_Studio2\resources\app\resources\win32\others\Build_Tools\Make\bin\make.exe`），`D:\Keil_v5\UV4\UV4.exe` **v5.38.0.0**，**ARMCC 5.06 update 6（build 750）**。

建议将上述原生 make 所在目录加入 PATH，在 PowerShell 中调用；实测 `C:\msys64` 的 make / bash 直接运行该 module 入口退出 1，不作为已验证的构建环境。

```powershell
cd bridge_fw
make module
# 若 Keil 安装路径不同：
make module KEIL="D:/Keil_v5/UV4/UV4.exe"
```

入口调用 `tools/build_module.ps1`，由 PowerShell 等待 UV4 `-r` 重建原生工程 `keil/fr2012a/module/module.uvprojx`（target `module`），不会走 GCC。产物均在 `bridge_fw/build/module-fr2012a/`：

- `bridge_module.axf`
- `bridge_module.hex`
- `bridge_module.bin`
- `build.log`（构建日志）

首次直接 UV4 `-r` 构建记录：0 错误、0 警告，Code 125612、RO-data 7660、RW-data 4868、ZI-data 10260；BIN 146232 字节。**P4 原生 make module 端到端验证已通过**：返回 0，module 0 错误、0 警告，脚本支持 Keil 路径覆盖并检查新鲜、非空 AXF / HEX / BIN；不表示硬件验证完成。详细范围与核对表见[模块整合说明](bridge_fw/docs/module/README.md)。

### dongle：保留 make / GCC 与原生 Keil

依赖 GNU make、Arm GNU Toolchain（`arm-none-eabi-`）；整机镜像目标还需兼容现有 Makefile 命令的 shell 环境。

```sh
cd bridge_fw
make dongle                         # 默认且唯一 CHIP=fr2012a
make dongle LOG=0 SLEEP=1            # 关闭日志，允许休眠
make dongle SLEEP=0                  # 台架调试：不休眠
make images                         # dongle BOOT + APP 整机镜像
```

GCC 产物：`bridge_fw/build/dongle-fr2012a/bridge_dongle.elf/hex/bin`；`LOG=0` 使用 `dongle-fr2012a-release/`，`SLEEP=0` 优先使用 `dongle-fr2012a-nosleep/`。BOOT 与整机镜像在 `bridge_fw/build/boot-fr2012a/dongle/`（`boot.elf/hex/bin`、`full.hex/bin`）。

Keil 分别打开 `bridge_fw/keil/fr2012a/dongle/dongle.uvprojx` 与 `bridge_fw/keil/fr2012a/boot_dongle/boot_dongle.uvprojx`；两者为独立原生工程，不调用 Makefile。本次 dongle Keil 验证未产生日志、UV4 窗口阻塞，已停止，不作成功结论。dongle GCC `__build TARGET=dongle` 已返回 0，编译隔离验证通过；原生 make 首次在 cmd 下因历史 `mkdir -p` 语法失败，仅预先用 PowerShell `New-Item -ItemType Directory -Force build/dongle-fr2012a` 创建目录后重跑成功，未修改历史 GCC 规则。此结果不覆盖 BOOT / images 或硬件验证。

**module 没有独立 BOOT，不得套用 dongle 的 APP_A `0x10020000` 或 `make images`。** module ROM 从 `0x10000000` 开始，以 `module.sct` 为准。

## 文档

- [module 整合说明与 P1–P4 核对表](bridge_fw/docs/module/README.md)
- [module 当前 UART 协议（D3 91 / version 03 / CRC32）](bridge_fw/docs/module/protocol.md)
- [FR2012A 引脚定义](bridge_fw/docs/pinmap_fr2012a.md)
- [功能规格](bridge_fw/docs/bridge_fw_spec.md)（早期键盘侧章节仅作历史参考）
- [实现清单](bridge_fw/docs/bridge_impl_checklist.md)（早期键盘侧章节仅作历史参考）
- [dongle OTA 页面说明](bridge_fw/web/ota/README.md)

## 相关与许可

- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless`）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

个人项目，按现状提供。FR2012A 厂商 SDK v2.2 完整纳入版本库，其文件遵循厂商原始许可；其他厂商资料与本地下载工具默认不纳入版本库。
