# QMK-Wireless

QMK 主控侧的三模无线客户端库（`bridge_fw_client/`）。键盘固件引入本库后，可通过 UART 协议（`D3 91` 帧，协议版本 v3）驱动 [wireless-firmware](https://github.com/dadato/wireless-firmware) 的 **FR2012** 三模模组，实现 BLE / 2.4G / USB 直通的模式与槽位切换、配对与绑定管理、电量与充电状态上报、RAW/VIA 通道、失联检测及模组硬复位等功能。

本库提供两个接入层次，调用方可按工程成熟度择一使用：

| 层次 | 头文件 | 内容 | 适用场景 |
|---|---|---|---|
| 通讯层 | `wb.h` | `wb_init()` / `wb_task()` 两个入口，配合状态 getter 与控制接口 | 已有自维护状态机的工程 |
| 键盘应用层 | `wb_kbd.h` | 不透明句柄 `wb_kbd_t` 与事件回调，内置 USB 优先、断线重连、身份同步、电量监测及空闲/待机/深睡功耗策略 | 希望以最小改动完成三模接入的键盘工程 |

模组命令集被隔离在 `src/module/` 的能力表之后。更换一款指令集不同的三模模组时，只需新增一个模组驱动目录，键盘业务代码无需修改。

## 仓库关系

| 仓库 | 内容 | 可见性 |
|---|---|---|
| **QMK-Wireless**（本仓库） | 主控侧客户端库 `bridge_fw_client`（`wb_*` 系列），随 QMK 键盘工程编译 | 公开 |
| [wireless-firmware](https://github.com/dadato/wireless-firmware) | 模组 / 接收器固件、BOOT、网页 OTA、烧录工具链、厂商 SDK | 私有 |

两侧通过 UART 协议（`D3 91` 帧，协议版本 v3）通信，协议定义见固件仓库的 [protocol.md](https://github.com/dadato/wireless-firmware/blob/V2/bridge_fw/docs/module/protocol.md)。

## 集成方式

在键盘的 `rules.mk` 中引入构建片段：

```make
include bridge_fw_client/wb.mk
# 可选；默认值即 FR2012 模组
# WB_MODULE = fr2012
```

### 通讯层接入

调用方需提供两份全局 `const` 描述对象，随后仅调用两个入口函数：

1. 定义 `wb_board_config_t`（引脚、波特率、身份信息）与 `wb_board_ops_t`（毫秒计时、UART 收发等回调），结构定义见 `wb_board.h`。
2. 在 `keyboard_post_init_kb()` 中调用 `wb_init()`。
3. 在 `housekeeping_task_kb()` 中调用 `wb_task()`。
4. 按需读取状态 getter（`wb_mode()` / `wb_linked()` / `wb_batt_pct()` / `wb_profile()` 等），或调用控制接口（`wb_mode_request()` / `wb_profile_next()` / `wb_pair()` / `wb_set_usb_ids()` 等）。

`WB_KC_*` 键码定义于 `wb_keycodes.h`，由键盘工程自行决定是否启用。

### 键盘应用层接入

使用 `wb_kbd.h` 时，调用方仅需提供一个静态句柄与三个回调：

```c
#include "wb_kbd.h"

static const wb_kbd_cfg_t kb_cfg = {
    .link     = { .tx_line = PAL_LINE(GPIOA, 9), .rx_line = PAL_LINE(GPIOA, 10) },
    .identity = { .usb_vid = 0x3A27, .usb_pid = 0xFFC1, .ble_name = "KB-BT1" },
    .battery  = { .sample = board_batt_sample },
};
static wb_kbd_t kb;

void keyboard_post_init_kb(void) { wb_kbd_init(&kb, &kb_cfg); }
void housekeeping_task_kb(void)  { wb_kbd_task(&kb); }
bool process_record_kb(uint16_t keycode, keyrecord_t *rec) {
    return wb_kbd_process_record(&kb, keycode, rec);
}
```

## 架构与多模组支持

模组差异全部收敛于 `src/module/` 的能力表，键盘业务代码中不出现任何模组命令字。当前内置 `fr2012` 驱动（FR2012 指令集），为 `WB_MODULE` 的默认值，构建时展开为 `-DWB_MODULE_FR2012=1`；驱动通过链接期唯一的 `extern const wb_module_t wb_module` 接入，不做运行时探测。

| 层次 | 目录 | 职责 | 不感知 |
|---|---|---|---|
| 应用层 | `src/app/` | 逻辑模式、功耗策略、UI 状态 | 命令码、报文布局 |
| 通用服务 | `src/core/` | 队列、ACK 停等、失联判定、HID 转发 | 具体模组型号 |
| 模组适配 | `src/module/` | 命令字、载荷编码、STATUS 布局、report_id | 键盘策略 |
| 帧层 | `src/proto/` | `D3 91` + CRC32 成帧与重同步 | 命令语义 |
| 传输 / 板级 | `src/transport/`、`src/board/` | USART 收发、引脚与回调 | 上层协议 |

新增一款指令集不同的三模模组，步骤如下：

1. 复制 `src/module/fr2012/` 为 `src/module/<name>/`，替换码表与 `parse_status` 实现；
2. 实现同一张 `wb_module_t` 能力表（定义见 `src/module/wb_module.h`）；
3. 在键盘 `rules.mk` 中指定 `WB_MODULE = <name>`，并在 `wb.mk` 中补充对应的 `ifeq` 分支。

键盘侧 `.c` 文件与 `wb_kbd.h` 均无需改动。

## 目录结构

```text
bridge_fw_client/
├── wb.mk                      键盘 rules.mk 一行 include 的构建片段
├── include/                   对外 API（键盘唯一可见，签名冻结）
│   ├── wb.h                   顶层公开 API
│   ├── wb_kbd.h               三模键盘应用层 API
│   ├── wb_kbd_config.h        config.h 风格配置项
│   └── wb_keycodes.h          可选 WB_KC_* 键码
├── src/
│   ├── app/                   三模键盘应用层（功耗、事件、身份同步）
│   ├── core/                  通用服务：session/queue、host 转发、逻辑模型
│   ├── module/                模组适配层
│   │   ├── wb_module.h        能力表 vtable（唯一接缝）
│   │   ├── fr2012/            FR2012 指令集
│   │   └── …                  其它指令集模组
│   ├── proto/                 UART 帧编解码
│   ├── transport/             传输抽象与 USART 实现
│   ├── board/                 板级配置与绑定
│   └── qmk/                   QMK 弱钩子适配
├── test/                      主机侧单元测试与 QMK/ChibiOS 桩
└── wb_kbd.h 等                根目录转发头，兼容既有 include 路径
```

## 文件说明

| 文件 | 层次 | 作用 |
|---|---|---|
| `include/wb.h` | API | 顶层公开 API：init/task、getter、控制接口 |
| `include/wb_kbd.h` | API | 面向三模键盘的完整封装：状态机、事件、功耗策略 |
| `src/app/wb_kbd.c` | L4 | 仅发送逻辑请求（`wb_req_t`），不含命令字 |
| `src/core/wb_session.c` | L3 | FIFO、逐帧 ACK 门控、模式/槽位切换、失联与硬复位 |
| `src/core/wb_host.c` | L3 | 按 `wb_hid_t` 类别将无线 HID 报告转发至 QMK host |
| `src/core/wb_types.h` | L3 | 逻辑模型：模式、无线状态、错误码、逻辑请求 |
| `src/module/wb_module.h` | L2 | 模组能力表：编码、解析、分类、report_id |
| `src/module/fr2012/*` | L2 | FR2012 命令字、STATUS 布局、HID report_id |
| `src/proto/wb_frame.c` | L1 | 帧编解码：`D3 91｜VER TYPE SEQ LEN｜PAYLOAD｜CRC32_LE` |
| `src/transport/wb_uart.c` | L1 | USART 实现，引脚与波特率取自 `wb_board_config` |
| `src/board/wb_board.c` | L0 | 板级全局绑定（应用层注入优先） |
| `src/qmk/wb_kbd_qmk.c` | 适配 | QMK 弱钩子的强实现（USB 在位、输入空闲） |

## 构建与测试

`test/` 目录自带 QMK / ChibiOS 桩（`quantum.h`、`action.h`、`hal.h`、`ch.h`、`raw_hid.h`、`host.h`、`report.h` 等），可在无键盘硬件的情况下独立编译与运行：

```sh
make -C bridge_fw_client/test        # 需要 gcc，产物默认输出到 %TEMP%
```

测试覆盖协议编解码与重同步、ACK 停等与重发、模式/通道切换、断链检测、HID/RAW 积压、STATUS/LED/OFFLINE、USB 身份同步、UART 传输及键盘应用层，共 6 个测试可执行文件：

| 可执行文件 | 覆盖范围 |
|---|---|
| `fr2012_client_test`（含 `-q8` / `-q7` 变体） | 帧层、会话层、HID/RAW、身份同步；三种队列深度 |
| `fr2012_uart_test` | 真实 `wb_uart.c`：半帧取消、25ms 保护窗、时间回绕 |
| `fr2012_kbd_test` | `wb_kbd` 应用层与硬断电冷启动 |
| `fr2012_mock_test` | 换模组验证：模拟驱动采用 `0x81` 命令码与 4 字节 STATUS，`wb_kbd.c` 未作修改仍通过 |

已验证的 Windows 环境：MSYS2 工具链（`C:\msys64\ucrt64\bin\gcc.exe` 与 `C:\msys64\usr\bin\make.exe`），全部用例通过。

## 已知限制

- BLE 链路下的 VIA 依赖 WebHID，需在浏览器中手动授权；离线环境必须本地注入 VIA 定义文件。
- BLE HID 连接间隔取 15 ms（Apple 平台下限），2.4G 私有链路为 7.5 ms，两者手感存在轻微差异。
- 针对 macOS 的 HOGP 合规改动（Protocol Mode 特征、移除 AUTHEN、15 ms 间隔）尚未在 mac 实机验证。

## 相关资源与许可

- 模组固件：[dadato/wireless-firmware](https://github.com/dadato/wireless-firmware)（私有）/ [Gitee 镜像](https://gitee.com/da_das/wireless-firmware)
- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless` 分支）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

本项目为个人项目，按现状提供。
