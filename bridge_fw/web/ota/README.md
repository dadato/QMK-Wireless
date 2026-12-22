# FR2012A BOOT 升级 Web 应用

纯静态网页，支持模组串口与接收器 USB HID 两条升级通路。两套 BOOT 共用 `boot_common.c/h`
和相同的 v3 帧结构：`D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE`（COMMAND 0x22 / ACK 0x23 / STATUS 0x20）。

| 通路 | 目标 | 通道 | 协议 |
| --- | --- | --- | --- |
| 模组 | FR2012A 模组 APP（≤160KiB） | WebSerial 921600 8N1（指令口 PA0/PA1 或 PD6/PD7） | APP `ENTER_BOOT(0x08)` → BOOT `GET_STATUS(mode=5,role=2,chunk=56)` → v3 `FW_BEGIN/DATA/END` |
| 接收器 | 接收器 Dongle APP（≤176KiB） | WebHID（BOOT EP4，FF01/usage1，64B报告） | 报告内 v3 COMMAND/ACK/STATUS，BOOT `role=1,chunk=48` |

## 运行

无框架、无构建、无网络。任选其一：

- 直接双击 `index.html`（Chrome/Edge 视 `file://` 为可信上下文）；
- 起本地静态服务（推荐，兼容性最好）：

```powershell
# 在 web/ota 目录下
python -m http.server 8000
# 浏览器打开 http://localhost:8000/
```

浏览器要求：Chromium 系（Chrome / Edge）。Firefox / Safari 不支持 WebHID / WebSerial。

## 使用

1. **选择固件**：`.bin`（推荐）或 Intel HEX `.hex`，加载时 4B 对齐补 `0xFF` 并计算 **CRC32（与v3帧同一套标准 CRC32）**；模组镜像上限160KiB（163840B），接收器镜像上限176KiB（180224B），加载阶段先接受最高176KiB，升级时按 BOOT STATUS 的角色再次校验。BOOT 必须为 v0.3.0 及以上（旧 v0.2.0 CRC16 BOOT 会被明确拒绝）。
2. **模组（串口）**：
   - USB-TTL 直连模组业务 UART（默认 PA0/PA1，921600 8N1；或 PD6/PD7），断开主控；
   - 「选择串口」→ 选 COM 口 → 读取 STATUS；
   - 「开始升级」→ 自动在 APP 发 `ENTER_BOOT(0x08)` 并轮询 `GET_STATUS` 直到 `mode=5,role=2,chunk=56`；
   - 按 56B 分片执行 `FW_BEGIN → FW_DATA×N → FW_END`；`FW_END` 成功 ACK 后等待 BOOT 搬运并确认新 APP 的 STATUS（首字节≠5）才报成功。
3. **接收器（USB HID）**：
   - 接收器需先进入 BOOT，再选择 BOOT 的 FF01/usage1 64B HID 接口；
   - `GET_STATUS` 校验 `mode=5,role=1,chunk=48`；按 48B 分片写入 Stage；
   - `FW_END` 成功 ACK 后 BOOT 搬运并复位；接收器 APP 不提供此 HID 查询，新 APP 运行需手动/VIA 验证。

BOOT STATUS 8B：`[mode=5, role(1接收器/2模组), major, minor, patch, chunk_max, app_valid, layout_version=1]`。

## 文件结构

```
web/ota/
├── index.html        双 Tab 界面（固件区 / 通道面板 / 阶段 / 进度 / 日志）
├── css/style.css
├── js/frame.js       v3 帧编解码（D3 91 03 CRC32）+ 增量解析器 + 错误码 + 镜像CRC32
├── js/serial_ota.js  WebSerial：ENTER_BOOT、v3 命令、严格 ACK、FW_*、APP 复验
├── js/hid_ota.js     WebHID：64B 报告承载 v3 COMMAND/ACK/STATUS、接收器升级
└── js/app.js         流程编排、固件解析（bin/hex）、UI 状态机
```

## 注意

- 模组和接收器共用 `boot_common.c/h`；修改帧、镜像 CRC32 或升级状态机时需同时回归两套 BOOT。
- `FW_BEGIN` 参数为 `total_len:u32 LE + crc32:u32 LE`，覆盖补齐后镜像；`FW_END` 与元数据记录同样使用标准 CRC32。
- 接收器仍须先用 ROM 工具烧入包含新 v3 BOOT 的整机镜像；模组可先烧 `bridge_boot_module.bin@0x10000000 + 0xFF填充 + bridge_module.bin@0x10020000` 整机镜像。
- 任何异常都可用 FR2012A ROM 串口工具（115200，PA0/PA1）重烧，无需额外硬件。

## 离线自检

浏览器控制台提供 `window.OtaDebug`：

```js
OtaDebug.crc32(new TextEncoder().encode('123456789')).toString(16)   // "cbf43926"
OtaDebug.frame.encode(0x22, 1, OtaDebug.frame.buildCommand(0x38))
OtaDebug.SerialOta.prepare(new Uint8Array([1,2,3]))                  // { total, crc(CRC32), data }
```
