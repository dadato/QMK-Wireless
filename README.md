# QMK-Wireless

面向 QMK 键盘的**无线接收器（USB Dongle）固件**：以 CH582F / FR2012A 作为 USB 无线接收端，经 **2.4G** 接收键盘侧无线模组上报的 HID 报文并转发给主机；配套主控侧（QMK）客户端库与浏览器 OTA 工具。

> 说明：CH582F/FR2012A 键盘侧模组及其 UART 协议（帧头 `AA 55`、命令/应答/CRC16）已停用并整体移除。键盘侧现使用 FR800x 无线模组，由 `bridge_fw_client/` 客户端库按 UART v3 协议驱动；本仓库的 `bridge_fw/` 仅保留接收器。

## 功能

- USB HID 复合设备（键盘 / Consumer / System / Raw HID），接收 2.4G 上报并转发
- 2.4G 配对、绑定与掉电记忆，链路心跳与断链防卡键（全键释放）
- HID LED 状态回传、主机挂起/恢复状态下发
- 常驻 BOOT + App 分区，浏览器 OTA 升级（USB HID 收包写 Stage）
- 芯片无关分层：换无线芯片只需新增 `port/<chip>/`

## 支持芯片

| 芯片 | 内核 | 适配层 | 工具链 |
|---|---|---|---|
| CH582F / CH583 | RISC-V | `bridge_fw/port/ch58x` | `riscv-wch-elf-`（MounRiver / WCH GCC） |
| FR2012A（FR800x） | Cortex-M3 | `bridge_fw/port/fr2012a` | `arm-none-eabi-`（Arm GNU Toolchain） |

## 目录结构

```text
bridge_fw/
  hal/            芯片无关硬件抽象接口（bridge_port.h）
  core/           HID / OTA / 配置 / 电源 / 模式
  port/<chip>/    芯片适配层（SDK 路径、源文件集合、BOOT 镜像）
  app/dongle      接收器板级定义与链接脚本
  boot/<chip>/    常驻 BOOT（OTA 搬运 / 收包恢复）
  docs/           功能规格、引脚与时序文档
  tools/          台架工具（协议客户端、日志）
  test_host/      主机侧单元测试桩
  web/debug       Web 调试控制台（历史：键盘侧 UART 协议）
  web/ota         Web OTA 升级页
bridge_fw_client/ 主控侧（QMK）客户端库：帧编解码、会话、键码映射
reference/        三模键盘方案参考
vendor/           厂商 SDK 与参考物料（默认不入库）
```

## 快速开始

依赖：GNU make、Python 3。CH58x 需 WCH / MounRiver RISC-V 工具链；FR2012A 需 Arm GNU Toolchain。

```bash
git submodule update --init          # 拉取 openwch/ch583 SDK

cd bridge_fw
make dongle                          # 接收器（默认 CHIP=ch58x，日志开启）
make dongle LOG=0 SLEEP=1            # 量产：移除日志代码、允许休眠
make images                          # BOOT + APP 合并为整机 hex
make dongle CHIP=fr2012a             # 切换到 FR2012A 适配层
```

常用参数：`CHIP=ch58x|fr2012a`、`LOG=0|1`、`SLEEP=0|1`（`SLEEP=0` 用于台架调试，避免休眠停 CPU 时钟后调试口失联）。

产物位置：

- 单镜像：`build/dongle/bridge_dongle.hex`
- `LOG=0`：`build/dongle-release/`
- `SLEEP=0`：`build/dongle-nosleep/`
- 整机合并：`build/boot/bridge_dongle_full.hex`

FR2012A 构建前需将厂商 SDK 放到 `vendor/FREQCHIP/FR8000U-SDK-v2.2`（该目录默认被忽略）。

## 文档

- [功能规格](bridge_fw/docs/bridge_fw_spec.md)（键盘侧章节为历史内容）
- [实现清单](bridge_fw/docs/bridge_impl_checklist.md)（键盘侧章节为历史内容）
- [CH58x 引脚定义](bridge_fw/docs/pinmap_ch58x.md)
- [FR2012A 引脚定义](bridge_fw/docs/pinmap_fr2012a.md)

键盘侧 UART 协议见 `bridge_fw_client/` 的实现与文档（UART v3）。

## 相关

- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless`）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

## 说明

个人项目，按现状提供。仓库内的厂商 SDK 与参考物料遵循其原始许可，且默认不纳入版本库；`bridge_fw/port/ch58x/sdk/ch583` 为 `openwch/ch583` 子模块。
