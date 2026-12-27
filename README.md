# QMK-Wireless

QMK 主控侧的**三模无线客户端库**（`bridge_fw_client/`）。键盘固件引入后即可通过 UART v3 协议驱动 FR2012A 三模模组（BLE / 2.4G / USB 直通），获得模式与槽位切换、配对与绑定管理、电量与充电状态、RAW/VIA 通道、失联检测与模组硬复位等能力。

库提供两个接入层次，按键盘工程成熟度二选一即可：

- **`wb.h` 通讯层**：`wb_init()` / `wb_task()` 加 getter 与控制接口，适合已有自己状态机的工程；
- **`wb_kbd.h` 键盘应用层**：不透明句柄 `wb_kbd_t` + 事件回调，内置 USB 优先、断线重连、身份同步、电量监测与空闲/待机/深睡功耗策略，键盘侧只需提供引脚与板级采样。

模组命令集被隔离在 `src/module/` 的能力表之后，换一款指令集不同的三模模组只需新增驱动，键盘业务代码不动。

## 仓库关系

| 仓库 | 内容 | 可见性 |
|---|---|---|
| **QMK-Wireless**（本仓库） | 主控侧客户端库 `bridge_fw_client`（`wb_*` 系列），随 QMK 键盘工程编译 | 公开 |
| [wireless-firmware](https://github.com/dadato/wireless-firmware) | 模组 / 接收器固件、BOOT、网页 OTA、烧录工具链、厂商 SDK | 私有 |

两者通过 UART v3 协议（`D3 91` 帧）通信，协议定义见固件仓库的 [protocol.md](https://github.com/dadato/wireless-firmware/blob/V2/bridge_fw/docs/module/protocol.md)。

## 集成方式

键盘 `rules.mk` 一行：

```make
include bridge_fw_client/wb.mk
```

然后像 QMK OLED 驱动一样零参数接入：

1. 在本键盘工程里定义两个全局 `const` 对象：`wb_board_config_t`（引脚、波特率、身份）与 `wb_board_ops_t`（毫秒计时、UART 收发等回调），结构见 `wb_board.h`。
2. `keyboard_post_init_kb()` 中调用 `wb_init()`。
3. `housekeeping_task_kb()` 中调用 `wb_task()`。
4. 按需读取 getter（`wb_mode()` / `wb_linked()` / `wb_batt_pct()` / `wb_profile()` …）或调用控制接口（`wb_mode_request()` / `wb_profile_next()` / `wb_pair()` / `wb_set_usb_ids()` …）。

`WB_*` 键码位于 `wb_keycodes.h`，由键盘自行决定是否启用。

若直接使用键盘应用层，则只保留句柄与三个回调：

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

## 多模组支持

模组差异被收敛在 `src/module/` 的一张能力表里，键盘业务代码不出现任何模组命令字：

| 层 | 目录 | 知道的 | 不知道的 |
|---|---|---|---|
| 应用层 | `src/app/` | 逻辑模式、功耗策略、UI 状态 | 命令码、报文布局 |
| 通用服务 | `src/core/` | 队列、ACK 停等、失联、HID 转发 | 具体模组型号 |
| 模组适配 | `src/module/` | 命令字、载荷编码、STATUS 布局、report_id | 键盘策略 |
| 帧层 | `src/proto/` | `D3 91` + CRC32 成帧 | 命令语义 |
| 传输 / 板级 | `src/transport/`、`src/board/` | USART、引脚与回调 | 上层协议 |

新增一款指令集不同的三模模组：

1. 复制 `src/module/fr2012/` 为 `src/module/<name>/`，改码表与 `parse_status`；
2. 实现同一张 `wb_module_t` 能力表（`src/module/wb_module.h`）；
3. 键盘 `rules.mk` 指定 `WB_MODULE = <name>`，再在 `wb.mk` 里加一个 `ifeq` 分支。

键盘 `.c`、`wb_kbd.h` 一个字都不用改。

## 目录结构

```text
bridge_fw_client/
├── wb.mk                      键盘 rules.mk 一行 include 的构建片段
├── include/                   对外 API（键盘唯一可见，签名冻结）
│   ├── wb.h                   顶层公开 API
│   ├── wb_kbd.h               三模键盘应用层 API
│   ├── wb_kbd_config.h        config.h 风格配置项
│   └── wb_keycodes.h          可选 WB_* 键码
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
└── wb_kbd.h 等                根目录转发头，兼容旧 include 路径
```

## 文件角色

| 文件 | 层 | 作用 |
|---|---|---|
| `include/wb.h` | API | 顶层公开 API：init/task、getter、控制接口 |
| `include/wb_kbd.h` | API | 面向三模键盘的完整封装：状态机、事件、功耗策略 |
| `src/app/wb_kbd.c` | L4 | 只发逻辑请求（`wb_req_t`），不含命令字 |
| `src/core/wb_session.c` | L3 | FIFO、逐帧 ACK 门控、模式/槽位切换、失联与硬复位 |
| `src/core/wb_host.c` | L3 | 把无线 HID 报告转发进 QMK host，按 `wb_hid_t` 类别 |
| `src/core/wb_types.h` | L3 | 逻辑模型：模式、无线状态、错误码、逻辑请求 |
| `src/module/wb_module.h` | L2 | 模组能力表：编码、解析、分类、report_id |
| `src/module/fr2012/*` | L2 | FR2012A 命令字、STATUS 布局、HID report_id |
| `src/proto/wb_frame.c` | L1 | 帧编解码：`D3 91｜VER TYPE SEQ LEN｜PAYLOAD｜CRC32_LE` |
| `src/transport/wb_uart.c` | L1 | USART 实现，引脚与波特率取自 `wb_board_config` |
| `src/board/wb_board.c` | L0 | 板级全局绑定（应用层注入优先） |
| `src/qmk/wb_kbd_qmk.c` | 适配 | QMK 强实现弱钩子（USB 在位、输入空闲） |

## 主机侧自测

`test/` 自带 QMK / ChibiOS 桩（`quantum.h`、`action.h`、`hal.h`、`ch.h`、`raw_hid.h`、`host.h`、`report.h` 等），可脱离键盘硬件独立编译运行：

```sh
make -C bridge_fw_client/test        # 需要 gcc，默认输出到 %TEMP%
```

覆盖协议编解码与重同步、ACK 停等与重发、模式/通道切换、断链检测、HID/RAW 积压、STATUS/LED/OFFLINE、USB 身份同步、UART 传输、键盘层，共 6 个可执行测试：

| 可执行 | 覆盖 |
|---|---|
| `fr2012_client_test`（含 `-q8`/`-q7` 变体） | 帧层、会话层、HID/RAW、身份同步；三种队列深度 |
| `fr2012_uart_test` | 真实 `wb_uart.c`：半帧取消、25ms 保护窗、时间回绕 |
| `fr2012_kbd_test` | `wb_kbd` 应用层与硬断电冷启动 |
| `fr2012_mock_test` | 换模组验证：假驱动用 `0x81` 命令码与 4 字节 STATUS，`wb_kbd.c` 不改仍通过 |

Windows 实测环境：原生 GNU Make（`D:\MounRiver\MounRiver_Studio2\...\Make\bin\make.exe`）+ `C:\msys64\ucrt64\bin\gcc.exe`，全部 PASS。

## 已知限制

- BLE 链路下 VIA 依赖 WebHID，浏览器需手动授权；离线环境必须本地注入 VIA 定义文件
- BLE HID 连接间隔取 15ms（Apple 下限），2.4G 私有链路仍为 7.5ms，两者手感略有差异
- 本轮针对 macOS 的 HOGP 合规改动（Protocol Mode 特征、去 AUTHEN、15ms 间隔）**尚未在 mac 实机验证**

## 相关与许可

- 固件仓库：[dadato/wireless-firmware](https://github.com/dadato/wireless-firmware)（私有）/ [Gitee 镜像](https://gitee.com/da_das/wireless-firmware)
- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless`）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

个人项目，按现状提供。
