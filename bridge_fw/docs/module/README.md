# FR2012A module 整合说明

[返回项目首页](../../../README.md) · [当前 UART 协议](protocol.md)

## 范围与分层

本项目仅支持 **FR2012A，Cortex-M3**。厂商 SDK 内的 FR800x 符号、路径和文件名保留，不做全局改名；对外统一称 FR2012A。

module 已整合到 `bridge_fw/`，与 dongle 分开组装、分开构建：

| 层 | 当前路径 | 职责 |
|---|---|---|
| 领域 | [core/module/domain](../../core/module/domain/) | 无线状态机、设备状态、电源策略、GPIO 配置 |
| 基础设施 | [core/module/infra](../../core/module/infra/) | 协议编解码、UART 有界队列与 ACK、Flash 记录 |
| 接口 | [core/module/include](../../core/module/include/) | 协议、上下文与领域接口 |
| 应用 | [app/module](../../app/module/) | 依赖组装、事件分流、状态上报 |
| HAL | [hal/module](../../hal/module/) | 硬件接口与板级引脚模型 |
| 平台 | [port/fr2012a/platform/module](../../port/fr2012a/platform/module/) | FR2012A SDK 后端、UART/GPIO/Flash 等实现 |
| 板级 | [port/fr2012a/board/module](../../port/fr2012a/board/module/) | 板级配置 |

迁移基线是**当前源工作树**，而不是仅含已提交内容的 archive。先前 archive 漏掉的本地改动已补齐：19 个本地 C 文件、24 个头文件及 `module.sct` 按当前源迁入；旧 refactor 骨架不混入。已核对全部 433 个源 components 文件与指定 SDK 哈希一致，无需改动 vendor。

统一 SDK：[vendor/FREQCHIP/sdk_v2.2/fr8000u-customer](../../../vendor/FREQCHIP/sdk_v2.2/fr8000u-customer/)。工程的 SDK 头文件、源码、库及 syscall 引用均指向此目录。

电量百分比由主控通过协议下发或使用模组 ADC 自采样；模组自动采样 PC2（充电，高有效）与 PD5（充满，低有效）并合并到 `battery_state` bit0/bit1，这两个引脚在 GPIO 表中保留。USB 由键盘主控直连，模组不提供 USB 设备栈；模组现有独立 BOOT，通过 v3 指令口 UART 升级，与接收器 BOOT 共用 [boot_common.c/h](../../boot/fr2012a/boot_common.c) 和相同的 v3 外层帧/BOOT 状态机。协议保留 `USB=2` 模式值仅表达模式/无线离线语义。

## Keil 构建入口

- APP 工程：[keil/fr2012a/module/module.uvprojx](../../keil/fr2012a/module/module.uvprojx)，target `module`。
- APP 包装脚本：[tools/build_module.ps1](../../tools/build_module.ps1)。
- BOOT 工程：[keil/fr2012a/boot_module/boot_module.uvprojx](../../keil/fr2012a/boot_module/boot_module.uvprojx)，target `boot_module`。
- BOOT 包装脚本：[tools/build_boot_module.ps1](../../tools/build_boot_module.ps1)。
- 实测 UV4：`D:\Keil_v5\UV4\UV4.exe`，v5.38.0.0。
- 编译器：ARMCC 5.06 update 6（build 750），不是 ARMClang / GCC。
- 实测原生 GNU Make 4.2.1：`D:\MounRiver\MounRiver_Studio2\resources\app\resources\win32\others\Build_Tools\Make\bin\make.exe`。建议将此目录加入 PATH，在 PowerShell 调用；`C:\msys64` 的 make / bash 直接运行 module 入口实测退出 1，不作为已验证环境。

从 `bridge_fw/` 调用：

```powershell
make module
make boot_module
# 可覆盖 UV4 路径：
make module KEIL="D:/Keil_v5/UV4/UV4.exe"
make boot_module KEIL="D:/Keil_v5/UV4/UV4.exe"
```

Makefile 仅包装 PowerShell，脚本等待 UV4 `-r` 重建并输出日志，再检查 axf / hex / bin 非空且为本次生成。也可在 Keil IDE 中直接打开上述原生工程。

输出目录：APP `bridge_fw/build/module-fr2012a/`（`bridge_module.axf/.hex/.bin`）；BOOT `bridge_fw/build/keil/fr2012a/boot_module/`（`bridge_boot_module.axf/.hex/.bin`）。BIN 均由工程 After Build 的 `fromelf.exe` 生成。

首次直接 UV4 `-r` 构建已成功：**0 错误、0 警告**；Code=125612、RO-data=7660、RW-data=4868、ZI-data=10260，BIN=146232 字节。该记录是 Keil 工程构建结果；P4 原生 `make module` 端到端验证也已通过：返回 0、module 0 错误 0 警告，PowerShell 包装支持 Keil 路径与 `make KEIL=` 覆盖，并检查新鲜、非空 AXF / HEX / BIN。两者均不等同于硬件或无线联调完成。

## 镜像与 Flash 边界

模组现有独立 BOOT。APP 从 `0x10020000` 运行，容量 `0x28000`（160 KiB）；Stage 与 APP 同大小，位于 `0x10048000..0x1006FFFF`；布局由 [layout.h](../../boot/fr2012a/layout.h)（`FR_BOOT_TARGET_MODULE=1`）与 [module.sct](../../port/fr2012a/ld/module.sct) 共同约束。接收器仍使用自身 176KiB APP/Stage 布局，共享同一份 `boot_common.c/h`。

| 区域 | 地址 / 约束 |
|---|---|
| BOOT ROM | `0x10000000`，128 KiB；`boot/keil/fr2012a/boot_module` |
| APP ROM | `0x10020000`，160 KiB；RO 从 `0x10022000`（FIXED） |
| Stage 暂存 | `0x10048000`，160 KiB |
| 元数据备份/当前 | Flash 偏移 `0x70000` / `0x71000`（双扇区提交） |
| 启动向量 RAM | `0x11000000`，长度 `0x100` |
| 用户 RAM | `0x11001000` 起，HEAP 上界 `0x1100E000` |

产品记录已迁移到 Stage/元数据之后、BLE 绑定区之前（512 KiB Flash，扇区 `0x1000`）：

| 偏移 | 用途 |
|---|---|
| `0x72000` | 工作模式、BLE 通道、地址代数与连接意图 |
| `0x73000` | BLE 产品名称 |
| `0x74000` | GPIO 引脚表 |
| `0x75000` | 电池采样配置 |
| `0x76000` | Dongle central 绑定 |
| `0x77000` | SDK BLE 本地绑定信息 |
| `0x78000` | 模组 BLE HID CCC 订阅状态（`FR_BOOT_TARGET_MODULE`） |
| `0x79000` | 模组 BLE 绑定主机地址，供定向回连广播（`FR_BOOT_TARGET_MODULE`） |
| `0x7A000` | 模组 BLE HID VID/PID（DIS PnP ID，默认 `0x3A27/0xFFC0`） |
| `0x7B000` | 模组 DIS 制造商名称与产品/型号名称（默认 `NUTWANG` / `LD7_OLED`） |
| `0x7C000` | 模组缓存的接收器 USB 标识（默认 `0x3A27/0xFFC1`、`SK32 Wireless`、`3Thihk`）与配对后自动同步开关（默认开启） |
| `0x7D000` / `0x7E000` / `0x7F000` | SDK BLE 绑定 / 远端服务 / 密钥区（`FACTORY_RESET` 会一并擦除） |

迁移后旧地址 `0x5B000..0x5FFFF` 上的模式/名称/引脚/电池记录不会自动搬移；升级到新布局后这些配置回落到默认值，BLE 原生绑定区保持原地址。BOOT 元数据也切换为新魔数与 CRC32；旧 v0.2 CRC16 记录会被安全忽略，结构有效的 APP 可继续直接启动，随后首次写入会生成新 CRC32 记录。烧录新布局建议使用“BOOT `0x10000000` + 空泡填充 `0xFF` 至 `0x10020000` + APP”的整机镜像。

### 模组 BOOT 升级流程

- 指令口：UART1 `PD6/PD7`（`FR_UART_USE_PA01=0`），921600 8N1；`PA0/PA1` 仅保留给芯片 ROM 烧录口（115200），不再承载桥协议。
- 外层帧与 APP 指令一致：`D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE`；请求 `TYPE=0x22`（`COMMAND`），载荷 `[cmd,param_len,params]`，应答 `TYPE=0x23`（`ACK`）载荷 `[0x22,seq,status]`。
- `GET_STATUS(0x38)` 在 BOOT 中先回 ACK 再回 8B `STATUS`：`[mode=5, role=2, ver_major, ver_minor, ver_patch, chunk_max=56, app_valid, layout=1]`；APP 的 `GET_STATUS` 仍返回原 8B 应用状态，因此主机以首字节 `5` 识别 BOOT。
- APP 中 `ENTER_BOOT(0x08)` 写入持久化 `REQUEST` 并等 ACK 发完后复位；BOOT 驻留。`FW_BEGIN(0x21)` 参数为 `total_len:u32 LE + crc32:u32 LE`（8B，与v3帧同一标准CRC32，覆盖4B对齐补齐后的完整镜像）；`FW_DATA(0x22)`、`FW_END(0x23)`、`FW_ABORT(0x24)` 与接收器命令号/状态码一致。FW_DATA 数据分片 4B 对齐，模组最大 56B，接收器 HID 最大 48B。BOOT 版本自 `0.3.0` 起使用 CRC32 镜像/元数据，旧 `0.2.0` CRC16 BOOT 会被 OTA 主机明确拒绝。
- 接收器 BOOT 仍走 USB HID FF01/usage1 64B 报告，但报告内改用相同 v3 帧；接收器 APP 的 VIA EP3 不支持 ENTER，需要先让接收器进入 BOOT。
- 共享升级核心 [boot_common.c](../../boot/fr2012a/boot_common.c) 负责 v3 参数校验、状态机、Stage 写入、统一 CRC32 镜像/记录校验、双元数据提交、断电重搬运与 APP 结构/栈指针检查；`FW_END` 成功 ACK 后先复位，BOOT 搬运到 APP 后跳转。升级完成后模组网页/主机应继续等待新 APP 的 `GET_STATUS`（非 mode 5）确认运行。

## P1–P4 完成核对表

| 阶段 | 核对项 | 当前结论 |
|---|---|---|
| P1 | 当前工作树基线、编译环境与 domain / infra / app / hal / platform / board 分层 | 已完成：19 C + 24 头 + module.sct 按当前源迁入，不混入旧 refactor |
| P2 | 原生 Keil 工程、统一 SDK 引用、Cortex-M3 / ARMCC5 与首次构建 | 已完成：首次 UV4 `-r` 0 错误 0 警告，产物与内存统计如上 |
| P3 | 指定 SDK 实编兼容差异、镜像与产品记录边界 | 已完成：433 components 文件哈希一致，无需兼容补丁或修改 vendor；独立 module 布局链接通过 |
| P4 | make module 包装、新鲜产物检查、文档与错误目录清理 | **已完成**：原生 GNU Make 4.2.1 返回 0，module 0 错误 0 警告；缺失 Keil 路径正确失败，默认目标仍为 dongle；错误顶层 bridge_fw_module 的 321 个文件及空目录已移除，桌面源保留 |

dongle 编译隔离：GCC `__build TARGET=dongle` 已返回 0。原生 make 首次在 cmd 下因历史 `mkdir -p` 语法失败，仅预先用 PowerShell `New-Item -ItemType Directory -Force build/dongle-fr2012a` 创建目录后重跑成功，未修改历史 GCC 规则。dongle Keil 验证未产生日志且 UV4 窗口阻塞，已停止，不作成功结论；BOOT / images 不在本次成功验证范围。

本核对表只记录源码整合、静态边界核实与已知构建结果，**不声称烧录、UART 实板、BLE / 2.4G、休眠或掉电持久化已完成硬件验证**。
