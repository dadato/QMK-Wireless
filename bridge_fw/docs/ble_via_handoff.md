# FR2012A BLE + VIA 交接记录

本文记录 FR2012A 模组在 BLE 下跑通 VIA 的改动、遗留点、烧录环境与硬件连接，供后续接手者复现。

最后更新：2026-12-24

## 1. 本轮改动（对 Windows 通路的影响待复测）

| 文件 | 改动 | 目的 |
|---|---|---|
| `port/fr2012a/platform/module/hid_service.h` | `HID_DEV` 增加 `HID_DEV_PROTO_MODE` | Protocol Mode（0x2A4E）是 HOGP 强制特征，macOS 会读，缺失会判定设备不合规 |
| `port/fr2012a/platform/module/hid_service.c` | 新增 Protocol Mode 的 READ/WRITE 分支；WRITE 忽略主机写入，恒保持 Report(1) | 本固件只实现 Report Protocol，若真的切到 Boot 会停止下发 vendor 报告 |
| `port/fr2012a/platform/module/hid_service.c` | `HID_INFO_IDX`、`HID_CONTROL_POINT_IDX`、`RAW_CONTROL_IDX` 去掉 `GATT_PROP_AUTHEN` | 主机用 Just Works 配对时没有 MITM，带 AUTHEN 的特性读写会被拒；HOGP 只要求 Encryption |
| `port/fr2012a/bridge_ble_fr2012a.c` | `fr_itvl_min()` 区分链路：BLE HOGP 用 12 单位（15ms），2.4G 私有链路仍用 6 单位（7.5ms） | Apple Accessory Design Guidelines 要求 Interval Min ≥ 15ms，小于该值的参数更新会被 macOS 拒绝 |

编译结果：`Code=134736 RO=7836 RW=5016 ZI=9348`，bin 155684 字节，0 error 0 warning。

## 2. 遗留点

| 编号 | 项目 | 状态 | 说明 / 下一步 |
|---|---|---|---|
| L1 | Protocol Mode 写入语义 | 已改，**未验证** | 第一版实现把主机写入值记录下来，Windows 写 0（Boot）后 vendor 报告不再下发（见 L2）。已改为忽略写入、读恒返回 1。需重新烧录复测 |
| L2 | Windows 通路回归 | **当前不通** | 第一版烧录后：设备可枚举（`0x3A27/0xFFC0`，`0xFF60/0x61`），STATUS `link=3`，但 hidapi 与 WebHID 的 RAW 写全部无响应，`raw_in=0`，VIA 停在欢迎页。修复版已编译未烧录 |
| L3 | 双 `0x1812` 实例 | 未做 | VIA 的 vendor 报告在第二个 HID 服务实例里。HOGP 实际只保证一个 HID Service，Apple 实现只解析第一个实例，macOS 可能看不到 `0xFF60/0x61`。建议把 `hid_raw_report_map` 的 vendor collection 合并进第一个 HID 服务的 report map（QMK 官方的做法），需注意 report ID 0 与 1..6 混用 |
| L4 | Service Changed（0x2A05） | 未实现 | macOS/Windows 都缓存 GATT 数据库。本轮改了 GATT 属性表，已配对过的主机可能继续用旧缓存。macOS 上测试前必须「忽略此设备」后重新配对；长期应由固件发 Service Changed 指示 |
| L5 | PnP ID 的 `vendor_id_source` | 未改 | `dev_info_service.h` 当前填 `0x01`（Bluetooth SIG），但值用的是 USB VID `0x3A27`；规范上应为 `0x02`（USB-IF）。Windows 已验证读作 `3A27/FFC0`，改动收益无法在 Windows 验证，故暂缓 |
| L6 | VIA 键位图点击 | 已知限制 | CDP 合成点击、合成 PointerEvent、真实鼠标注入三种方式都能落到 canvas（页面确认收到 pointerdown/mousedown/pointerup），但键位不进选中态；同页其它 DOM 控件点击正常。与 BLE 链路无关，需人手点选复核 |
| L7 | VIA 定义加载 | 需手动注入 | VIA 3 网页版从服务器拉 `/definitions/<ver>/<vpId>.json`，离线环境不可用。当前做法：写 `localStorage['via-app-store']` 的 `definitions['3a27/ffc0'] = { v3: <定义> }`，并把 `definitionIndex.supportedVendorProductIdMap[975699904] = { v3: true }`，再开 `settings.showDesignTab` 便于确认 |
| L8 | 15ms 连接间隔手感 | 未评估 | 改后 BLE 键盘上报间隔从 7.5ms 变 15ms，需实测延迟与丢键情况；2.4G 链路不受影响 |
| L9 | 2.4G 路径回归 | 本轮未测 | USB 接收器 `0x3A27/0xFFC1` 应作为对照组复测一次，确认 `fr_itvl_min()` 的改动没有影响私有链路 |
| L10 | 烧录串口稳定性 | 待恢复 | 本轮先出现 `ClearCommError failed (PermissionError(13))`，随后 COM11 消失（`FileNotFoundError`）。已核实系统里连 `Ports` 类设备都不存在，是整个 USB-UART 工具掉线，不是 COM 号变化。恢复步骤见 4.2 |

## 3. 烧录环境

### 3.1 编译

```
cwd = bridge_fw
powershell -ExecutionPolicy Bypass -File .\tools\build_module.ps1 -Keil D:/Keil_v5/UV4/UV4.exe
```

- Keil：`D:/Keil_v5/UV4/UV4.exe`（uVision 命令行构建）
- 产物：`bridge_fw/build/module-fr2012a/bridge_module.bin`（另有 `.hex`、`.axf`）
- `.axf` 的 User command 会自动 `fromelf --bin` 生成 bin

### 3.2 烧录（串口直烧，不依赖浏览器）

脚本：`bridge_fw/tools/flash_serial.py`（本轮从临时目录整理入库）

```
python bridge_fw/tools/flash_serial.py COM11
```

- `BIN` 默认按脚本位置推导为 `bridge_fw/build/module-fr2012a/bridge_module.bin`，目录布局变化时需核对
- 串口口可由第一个命令行参数覆盖，不传则用 `COM11`
- **前置条件**：工具的 CDC 口必须先映射到模组协议口 `UART4`（`COM MAP 4` + `COM BAUD 921600`），细节见 4.4
- 串口参数 921600 8N1，`timeout=0.05`、`write_timeout=2`
- 写入节流：`max(5ms, wire_time + 0.5ms)`，**不要调用 `ser.flush()`**（Windows 上等价 reset_input_buffer + reset_output_buffer，会丢掉应答）

### 3.3 BOOT 帧协议（v3）

```
D3 91 | VER(3) | TYPE | SEQ | LEN | payload | CRC32_LE（覆盖 VER..payload）
```

| TYPE | 方向 | 说明 |
|---|---|---|
| 0x20 | 模组→主机 | STATUS，8 字节：`mode, channel/role, link, led, battery, batteryState, intent, profileTag` |
| 0x22 | 主机→模组 | COMMAND |
| 0x23 | 模组→主机 | ACK，3 字节：`req_type, req_seq, status` |

- CMD：`GET_STATUS=0x38`、`ENTER_BOOT=0x08`、`FW_BEGIN=0x21`（8B：total LE + crc LE）、`FW_DATA=0x22`（4B offset LE + data）、`FW_END=0x23`
- BOOT 模式 `mode=5`，chunkMax 56 字节，BOOT 版本 0.3.0
- **ENTER_BOOT 后必须静默等待约 2s 再轮询**：复位条件要求 UART 空闲，持续发 GET_STATUS 会让它一直忙

### 3.4 烧录时的常见踩坑

1. **先停掉占串口的程序**。`kb_uart_server.py`（测试用假键盘）会独占 COM 口，不停掉必然烧写失败。
2. 收到 ACK 后要**先把同一批 RX 里的后续帧全部归档**再返回，否则紧跟的 STATUS 会被丢掉，表现为"永远等不到 STATUS"。
3. 串口解析 SOF 失败时，若缓冲区末尾是孤立的 `0xD3`，必须保留这 1 字节，否则整帧丢失（曾造成 13%~20% 的假丢包）。

### 3.5 Skill 来源

- 项目内：`.trae/skills/fr2012-flash`（FR2012A 烧写流程：FreqChip_Download + DAPLink 控制）
- 全局：`uartspii2c`（USB 转 UART/SPI/I2C 工具板，含串口 hex 协议与 DLL API）、`stm32f429-uart-usb`（本机 STM32 USB-UART 工具的控制方式）

## 4. 硬件连接

### 4.1 链路拓扑

```text
                        ┌── UART1 ── 接收器 PA0/PA1（ROM UART0）
                        ├── UART2 ── 接收器 PA5（日志 UART2 TX）
                        ├── PA2   ── 接收器 RSTN
PC ──USB── STM32F429 ───┤
     串口工具           ├── UART3 ── 模组 PA0/PA1（ROM UART0，烧录/复位）
   (CAFE:4295)          ├── UART4 ── 模组 PD6/PD7（协议 UART，VIA + BOOT v3）
                        ├── UART5 ── 模组 PA5（日志 UART2 TX）
                        └── PA3   ── 模组 RSTN

PC ──USB── 接收器 FR2012A（0x3A27/0xFFC1，SK32 Wireless）
PC ──BLE── 模组  FR2012A（0x3A27/0xFFC0，HOGP，GAP 名 LD7_OLED）
```

工具是 **1 个标准 CDC COM 口分时映射 6 路 UART**，因此 `COM11` 到底通向哪一路取决于当前的 `COM MAP`。烧 APP 与 ROM 烧录用的是不同 UART，切换时必须重新映射。

### 4.2 串口工具（STM32F429 UART-USB）

| 项 | 取值 |
|---|---|
| USB 标识 | `VID 0xCAFE / PID 0x4295` |
| 标准 CDC | 1 个 Windows COM 口（本例 `COM11`），只透传当前映射 UART 的原始数据，固定 8N1、1200～921600、无硬件流控 |
| 厂商控制台 | 接口 2，WinUSB，Bulk OUT `0x03` / IN `0x83`，ASCII 行协议（大写、CRLF、无回显、单行 ≤159 字符） |
| 通道引脚 | UART1 `PB6/PB7`、UART2 `PD5/PD6`、UART3 `PD8/PD9`、UART4 `PC10/PC11`、UART5 `PC12/PD2`、UART6 `PC6/PC7` |
| 控制台脚本 | `.trae/skills/stm32f429-uart-usb/scripts/uart_console.py` |

日常切到模组协议口（VIA / BOOT v3 用）：

```powershell
python .trae\skills\stm32f429-uart-usb\scripts\uart_console.py cmd "UART 4 BAUD 921600" "COM MAP 4" "COM BAUD 921600"
```

- **WinUSB 控制台同一时刻只能被一个进程持有**：Web API（`http://127.0.0.1:8080/api/*`）在跑时先停它，否则脚本报 `device has no langid` 或找不到设备。
- 切换映射会清空所有 UART 的收发队列；带离线缓存的 UART 在切过来时会先吐出缓存的 256B 旧数据，做协议测试前先读空或关缓存。
- **掉线恢复**（本轮遇到的就是这个）：先拔掉工具 USB，等 2s 重插，再 `uart_console.py list` 确认厂商接口与 COM 口都在；若系统里连 `Ports` 类设备都没有，说明整个工具掉线，不只是 COM 号变了。
- 工具复位脚 `PA2`/`PA3` 是推挽输出，可主动拉低/拉高；模组 `RSTN` 自带上拉，接线自检用 `GPIO MODE PA3 HIZ` + `GPIO READ PA3`，正常应为 `idr=1`。

### 4.3 接线表

模组侧（FR2012A，键盘角色）：

| 模组引脚 | 接到 | 用途 |
|---|---|---|
| `PA0` / `PA1` | 工具 `UART3`（RX/TX 交叉） | ROM UART0：ROM bootloader 烧录 + `freqchip` 握手 |
| `PD6` / `PD7` | 工具 `UART4`（RX/TX 交叉） | 协议 UART，921600：UART v3 帧、VIA RAW、BOOT v3 应用烧录 |
| `PA5` | 工具 `UART5` RX | UART2 调试日志 TX，921600 8N1 |
| `RSTN`（QFN32 pin1） | 工具 `PA3` | 低有效复位，内部约 10k 上拉 + 外接 470nF |
| `PD0` | 工具 `DAC1`（PA4） | 电池电压模拟（当前固件 ADC 已禁用，仅旧版用） |
| `PC2` | 工具 `PA6` | 充电检测（高=充电中） |
| `PD5` | 工具 `PA7` | 充满检测（低=充满） |

接收器侧（FR2012A，dongle 角色）：

| 接收器引脚 | 接到 | 用途 |
|---|---|---|
| `PA0` / `PA1` | 工具 `UART1` | ROM UART0 烧录 |
| `PA5` | 工具 `UART2` | 调试日志 TX |
| `RSTN` | 工具 `PA2` | 复位控制 |
| `PA4` / `PA5` | USB D+/D- | 直插 PC |

协议口走 `PD6/PD7` 的前提是 `bridge_fw/hal/module/pin_map.h` 里 `FR_UART_USE_PA01 == 0`（当前默认值，工程内无覆盖）。若改成 1，协议口退回 `PA0/PA1`，与 ROM 烧录共用工具 `UART3`，此时不能再靠切换 UART 隔离烧录与业务口。

### 4.4 两条烧录路径

| 路径 | 入口 | 工具映射 | 速率 | 镜像起点 | 用途 |
|---|---|---|---|---|---|
| ROM 烧录 | 模组 `PA0/PA1` | `COM MAP 3` | 115200 | `0x10000000` | 首次烧写、救砖、烧 BOOT |
| 应用 BOOT v3 | 模组 `PD6/PD7` | `COM MAP 4` | 921600 | 由 BOOT 帧 `FW_BEGIN` 指定 | 日常迭代 APP，不碰 ROM |

`tools/flash_serial.py` 走第二条路径，因此执行前必须先 `COM MAP 4`，否则帧发到 ROM 口不会有任何响应。

### 4.5 主机侧标识

| 对象 | 参数 |
|---|---|
| 被测模组 | FR2012A，BLE HOGP + USB，`VID 0x3A27 / PID 0xFFC0` |
| BLE 地址 | `C0:11:13:6A:F6:71`（通道 2；末字节与通道号对应） |
| 上位机串口 | `COM11` = 工具 CDC 口，当前映射 `UART4`（模组协议口） |
| USB 接收器（对照） | `VID 0x3A27 / PID 0xFFC1`，product string `SK32 Wireless`，复合接口 `MI_00..MI_03` |
| 主机侧 HID 接口 | BLE 下由 mshidumdf 生成，path 含 `00001812`，`usage_page=0xFF60(65376) usage=0x61`，report id 0，IN/OUT 各 32 字节 |
| 键盘 GAP 名称 | `LD7_OLED`（HID 枚举的 product_string） |
| VIA 定义名 | `SK32 WIRELESS BLE VIA`（加载后 VIA 顶部显示的定义名） |

### 4.6 GATT 结构现状

- **两个 HID 服务（0x1812）实例**：
  - 实例一：键盘/鼠标，report id 1/2/3/4/6，含 Protocol Mode、Boot 报告、HID Information、Control Point
  - 实例二：vendor-only，隐式 report id 0，32B IN + 32B OUT，承载 VIA 的 RAW 命令
- Device Information Service 带 PnP ID（0x2A50），值 `0x3A27/0xFFC0`

### 4.7 测试用假键盘（复测必需）

`bridge_fw/tools/kb_uart_server.py` 占住 LED 侧串口，模拟 LD7 键盘侧固件：自动 ACK 上行帧、应答 VIA 命令、每 5s 把统计写到 `kb_uart_server.json`（`raw_in / acked / cmds / req_log / crc_err / status`）。

```
python bridge_fw/tools/kb_uart_server.py
```

依赖同目录 `ble_via_func.py`（VIA 命令实现，含完整回显逻辑）。

**注意**：该脚本会独占 COM 口，烧录前必须先停。

## 5. 复测步骤（Windows）

1. 确认工具在线（4.2），把 CDC 口映射到模组协议口：`UART 4 BAUD 921600` + `COM MAP 4` + `COM BAUD 921600`
2. 停掉 `kb_uart_server.py` → 编译 → 烧录 → 等模组复位重连
3. 启动 `kb_uart_server.py`，确认 `status` 的 `link` 为 3（已连接）
4. 用 hidapi 直连验证 RAW 往返：发 `0E 02 14 1C` 应回 `0E 02 14 1C`，同时 `raw_in` 递增
5. 打开 `https://usevia.app`，点「授权设备」→ 在选择器里**先点第一行设备**（"连接"按钮才会变亮）→ 点「连接」
6. 确认进入配置界面、错误徽标为 0、层 0~3 可切换、键位图显示 7 键
7. 在页面里用 `sendReport(0, [0x05, layer, row, col, kc_lo, kc_hi])` 写一个键，再用 `[0x04, layer, row, col]` 读回，确认一致
8. 2.4G 对照组：插 USB 接收器（`0xFFC1`），确认键盘输入与 VIA 通路正常

## 6. 参考资料

- 实测结论与环境证据：仓库根 `full_test_results.json`，章节 `ble_via_webhid_20261223`
- CH58x（`main` 分支）参考实现：`bridge_ble_hidsvc.c` 的 `hidAttrTbl` / `vhidAttrTbl` 与 `hidReportRawInProps` / `hidReportRawOutProps`
- VIA 3 网页协议：`KeyboardAPI._hidCommand` 会把响应前 `len(req)-1` 字节与请求逐字节比对，不匹配即抛 `Receiving incorrect response for command`，无重试、无超时
- 串口工具通道与接线实例：`.trae/skills/fr2012-flash/SKILL.md` 第「使用 STM32F429 串口工具烧录」节
- 工具控制台命令全集：`.trae/skills/stm32f429-uart-usb/SKILL.md`；硬件协议见 `C:\Users\Administrator\Desktop\qmk\uart-usb-tool\docs\使用与协议.md`
- 模组引脚表：`bridge_fw/docs/pinmap_fr2012a.md` 第 2 节
