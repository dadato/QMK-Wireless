# QMK-Wireless

QMK 主控侧的 **FR2012A 无线桥客户端库**（`bridge_fw_client/`）。键盘固件引入本库后即可驱动 SK32 / FR2012A 无线模组：UART v3 协议、模式与通道切换、电量上报、RAW/VIA、配对与 profile 管理。

模组与接收器固件（`bridge_fw`、厂商 SDK、BOOT、网页 OTA、烧录工具链）已拆分到 **wireless-firmware**：

- GitHub：<https://github.com/dadato/wireless-firmware>（私有）
- Gitee：<https://gitee.com/da_das/wireless-firmware>（私有）

## 集成方式

像 QMK OLED 驱动一样零参数接入：

1. 在本键盘工程里定义两个全局 `const` 对象：`wb_board_config_t`（引脚、波特率、身份）与 `wb_board_ops_t`（毫秒计时、UART 收发等回调），结构见 `wb_board.h`。
2. `keyboard_post_init_kb()` 中调用 `wb_init()`。
3. `housekeeping_task_kb()` 中调用 `wb_task()`。
4. 按需读取 getter（`wb_mode()` / `wb_linked()` / `wb_batt_pct()` / `wb_profile()` …）或调用控制接口（`wb_mode_request()` / `wb_profile_next()` / `wb_pair()` / `wb_set_usb_ids()` …）。

`WB_*` 键码位于 `wb_keycodes.h`，由键盘自行决定是否启用。

## 文件角色

| 文件 | 作用 |
|---|---|
| `wb.h` | 顶层公开 API：init/task、getter、控制接口 |
| `wb_proto.c/.h` | UART v3 帧编解码：`D3 91｜VER TYPE SEQ LEN｜PAYLOAD｜CRC32_LE` |
| `wb_session.c/.h` | 会话层：FIFO、逐帧 ACK 门控、模式/通道切换、STATUS 与 RAW |
| `wb_transport.h` | 传输抽象（可移植层与平台层之间的 L1 边界） |
| `wb_uart.c/.h` | USART1 传输实现，引脚与波特率取自 `wb_board_config` |
| `wb_board.h` | 板级解耦缝：`wb_board_config_t` / `wb_board_ops_t` |
| `wb_host.c/.h` | 把无线 HID 报告转发进 QMK host 的驱动 |
| `wb_kbd.c/.h`、`wb_kbd_config.h`、`wb_kbd_qmk.c` | 键盘集成层与 QMK 适配 |
| `wb_keycodes.c/.h` | 可选 `WB_*` 键码层 |

## 主机侧自测

`test/` 自带 QMK / ChibiOS 桩（`quantum.h`、`action.h`、`hal.h`、`ch.h`、`raw_hid.h`、`host.h`、`report.h` 等），可脱离键盘硬件独立编译运行：

```sh
make -C bridge_fw_client/test        # 需要 gcc，默认输出到 %TEMP%
```

覆盖协议编解码、TX 队列深度（默认 / 8 / 7）、UART 传输与键盘层。

## 相关与许可

- 键盘固件：[dadato/qmk_firmware](https://github.com/dadato/qmk_firmware)（`feat/sk32-wireless`）
- SK32 ChibiOS HAL：[ChibiOS-Contrib PR #452](https://github.com/ChibiOS/ChibiOS-Contrib/pull/452)（已合并）

个人项目，按现状提供。
