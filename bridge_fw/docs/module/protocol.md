# FR2012A module 当前 UART 协议

[模块整合说明](README.md) · [项目首页](../../../README.md)

本文按当前 [protocol_v2.h](../../core/module/include/protocol_v2.h)、[protocol_v2.c](../../core/module/infra/protocol_v2.c)、[uart_link.c](../../core/module/infra/uart_link.c)、[HAL 实现](../../port/fr2012a/platform/module/hal_context.c) 和 [pin_map.h](../../hal/module/pin_map.h) 编写。源码名称仍为 `protocol_v2`，**线上版本实际为 `0x03`**。旧模组规范中的 `A5 5A / 02` 已过期，不是当前协议依据。

## 架构与 UART

```text
键盘主控（HID / RAW / 模式 / 电量 / GPIO 配置）
  ↕ UART
HAL 接收中断 / TX DMA → uart_link 有界队列 → protocol_v2 编解码
  → app/module 事件分流 → domain 状态机 / GPIO / 电源
  → FR2012A 平台 BLE 或 2.4G 后端 → 无线主机 / dongle
```

- UART：**921600 baud、8 数据位、1 停止位、无奇偶校验**；当前实现未配置 RTS/CTS 流控。
- 当前模组使用 UART1：**PD6=RX、PD7=TX**（`FR_UART_USE_PA01=0`，复用功能 5，CPU 域、上拉）；`PA0/PA1` 仅保留给芯片 ROM 烧录口（115200），不承载桥协议。若编译定义为 1 才会切回 UART0 PA0/PA1（仅兼容旧测试接线）。
- RX 开启 FIFO，中断阈值为至少 1 字节；中断排空 FIFO，将字节写入环缓冲，主循环再解码 / 分发，不采用定长 RX DMA。
- TX 用 DMA Channel0 发完整帧，主循环处理 DMA 完成并等 UART 空闲；不是每字节阻塞发送。
- [uart_context.h](../../core/module/include/uart_context.h)：RX 环缓冲 256 槽（保留一个空槽）；字节间隔超过 20 ms 重置解码，溢出时丢弃当前缓冲并复位解码。TX 队列 8 槽、独立 RAW 队列 8 条。

## 帧格式与 CRC

| 偏移 | 字节数 | 内容 |
|---|---:|---|
| 0 | 2 | SOF：`D3 91` |
| 2 | 1 | version：`03` |
| 3 | 1 | type |
| 4 | 1 | seq：8 位序号 |
| 5 | 1 | payload_len：0–64 |
| 6 | N | payload |
| 6+N | 4 | CRC32，小端 |

总长 `10+N`，最大 74 字节。CRC 覆盖 **version、type、seq、payload_len 与 payload**，不含 SOF 或 CRC 自身。算法为反射 CRC32：多项式 `0xEDB88320`、初值 `0xFFFFFFFF`、末异或 `0xFFFFFFFF`。解码器按字节寻找帧头，检查版本、type、长度和 CRC；不能将 CRC 失败帧当成有效命令。

## type 与载荷

下表为正常使用方向；已知 type 不意味着模块对所有入站方向都提供业务处理。

| type | 名称 | 正常方向 | payload |
|---|---|---|---|
| `20` | STATUS | module → 主控 | 固定 8 字节，见下节 |
| `21` | HID_INPUT | 主控 → module | `report_id, flags, length, data[length]` |
| `22` | COMMAND | 主控 → module | `command_id, param_len, params[param_len]` |
| `23` | ACK | 双向 | 固定 3 字节：`ack_type, ack_seq, status` |
| `24` | EVENT | module → 主控 | `event_id, param_len, params`；构建接口参数最多 8 字节 |
| `25` | HID_OUTPUT | module → 主控 | 固定 1 字节 `led_mask`；入站也有事件处理入口 |
| `26` | GPIO_STATE | module → 主控 | 固定 8 字节：`levels:uint32 LE, valid_mask:uint32 LE` |
| `27` | RAW | 双向 | **固定 32 字节**，不带 HID 的三字节前缀 |
| `28` | BATTERY_VOLTAGE | module → 主控 | 固定 12 字节，电压查询响应 |
| `29` | RF_TEST_STATUS | module → 主控 | 固定 9 字节，射频测试状态查询响应 |
| `2A` | BUILD_TIME | module → 主控 | 固定 8 字节，APP 编译时间查询响应，见下节 |

HID_INPUT 的 `flags` 必须为 0，载荷长度必须等于 `3+length`。当前模块入站只接受：

| report_id | 报告 | data 字节数 |
|---|---|---:|
| 1 | 6KRO 键盘 | 8 |
| 2 | NKEY 键盘 | 31 |
| 3 | 鼠标 | 4 |
| 4 | Consumer / 多媒体 | 2 |
| 5 | System / 电源键 | 1 |

RAW 使用 type `27`，不能作为 report_id=6 的 UART HID_INPUT 发送。BLE / 2.4G 的后续传输由平台后端适配，不改变主控 UART 载荷格式。

### STATUS：固定 8 字节

按序为 `mode, channel, link_state, led_mask, battery_percent, battery_state, link_intent, profile_tag`。应用周期上报间隔为 200 ms，状态查询及部分配置变更会主动触发上报。

- `mode`：0=BLE，1=DONGLE（2.4G），2=USB 模式标记。USB 由主控直连，模组不提供 USB / OTA 栈。
- `channel`：BLE 通道 0–2。
- `link_state`：0=IDLE，1=ADVERTISING，2=CONNECTING，3=CONNECTED，4=OFFLINE。
- `led_mask`：主机 HID LED 状态，另保留 `0x80`=充电、`0x40`=充满标记；不要将这些高位当作标准键盘锁定灯。
- `battery_percent`：0–100，`0xFF` 表示未知；外部模式由主控下发，自采样模式由模组按电压计算。
- `battery_state`：bit0=充电、bit1=充满、bit2=低电量。模组自动采样 PC2（高有效，充电）与 PD5（低有效，充满），bit0/bit1 为采样结果与主控 `3A` 下发位的按位或；bit2 低电仅来自主控下发。
- `link_intent`：0=NONE，1=RECONNECT，2=PAIRING，3=CLEAR_BONDING。
- `profile_tag`：当前生效 GPIO 表的 CRC-8 指纹，多项式 `0x07`、种子 `0xA5`，依次计算条数和所有 5 字节条目；用于核对配置，不是持久化完成证明或无碰撞标识。

### COMMAND 表

参数长度独立于外层 payload_len，必须满足 `payload_len=2+param_len`。结构体便捷构建接口只容纳 16 参数字节；更长 GPIO 表使用 raw command 构建接口，不能截断。

| ID | 命令 | 参数 |
|---|---|---|
| `08` | ENTER_BOOT | 0 字节：写入持久化 BOOT 请求，等 ACK 发送完成后复位进入模组 BOOT |
| `31` | SET_MODE | 1 字节 mode（0/1/2；当前越界值回落 BLE），受理后保存 / 复位 |
| `32` | SET_CHANNEL | 1 字节 channel（0–2；当前越界值回落 0），切换通道 / 重启广播 |
| `33` | RECONNECT | 0 字节，设置回连意图 |
| `34` | PAIR | 0 字节，设置配对意图 |
| `35` | CLEAR_BONDING | 0 字节，清理绑定并安排保存 / 复位 |
| `36` | SLEEP | 0 字节，停止广播并置 OFFLINE；不应理解为已经进入硬件深睡 |
| `37` | RESET | 0 字节，安排复位 |
| `38` | GET_STATUS | 0 字节，主动上报状态 |
| `39` | SET_OFFLINE | 1 字节，非零=离线，0=恢复连接流程 |
| `3A` | SET_BATTERY_STATUS | 2 字节：percent（0–100，不能写入 `FF`）、battery_state |
| `3B` | SET_BLE_NAME | 0–12 字节可打印 ASCII（`20`–`7E`）；0 长度恢复默认名称，是否受理取决于当前后端 |
| `3C` | SET_PIN_CONFIG | 5×条数字节，1–12 条，验证并应用到 RAM / GPIO |
| `3D` | COMMIT_PIN_CONFIG | 0 字节，保存当前生效表；先确认 SET 成功再提交 |
| `3E` | RESET_PIN_CONFIG | 0 字节，恢复默认表（当前为零条额外 GPIO） |
| `40` | GET_PIN_STATE | 0 字节，触发 GPIO_STATE |
| `41` | CONFIG_BATTERY_SAMPLE | 4 字节：period_ms:uint16 LE（20–60000）、divider_ratio:uint16 LE（倍率×10，10–640，55表示1:5.5） |
| `42` | SET_BATTERY_SOURCE | 1 字节：0=外部输入，1=模组自采样；同时作为ADC关闭/开启开关 |
| `43` | GET_BATTERY_VOLTAGE | 0 字节，触发 BATTERY_VOLTAGE |
| `44` | SET_USB_NAME | 1–21字节可打印ASCII产品名，不能全空格；仅已连接DONGLE模式；模组同步缓存到Flash `0x7C000` |
| `45` | SET_USB_IDS | 4字节VID:uint16 LE、PID:uint16 LE，均非零，默认 `0x3A27/0xFFC1`；仅已连接DONGLE模式；模组同步缓存到Flash `0x7C000` |
| `49` | SET_BLE_IDS | 4字节VID:uint16 LE、PID:uint16 LE，均非零；模组本机处理，写入Flash `0x7A000`并立即更新BLE DIS PnP ID |
| `4A` | GET_BUILD_TIME | 0 字节，触发 BUILD_TIME，返回模组 APP 编译日期时间 |
| `4B` | SET_BLE_BATTERY_REPORT | 1 字节：0=禁止、1=允许蓝牙模式 BAS 电量通知；默认允许，运行时开关 |
| `4C` | FACTORY_RESET | 0 字节，擦除全部模组产品记录与 BLE 绑定区并复位，恢复出厂默认 |
| `4D` | SET_BLE_MANUFACTURER | 0–24 字节可打印 ASCII；0 长度恢复默认 `NUTWANG`，写Flash `0x7B000`并立即更新 DIS |
| `4E` | SET_BLE_PRODUCT_NAME | 0–24 字节可打印 ASCII；0 长度恢复默认 `LD7_OLED`，写Flash `0x7B000`并立即更新 DIS 型号名 |
| `4F` | SET_USB_MANUFACTURER | 1–21 字节可打印 ASCII 厂商名，不能全空格，默认 `3Thihk`；仅已连接DONGLE模式；模组同步缓存到Flash `0x7C000` |
| `50` | SET_USB_AUTO_SYNC | 1 字节：0=关闭、1=开启（默认开启）；控制缓存的USB ID/产品名/厂商名是否在配对完成后自动同步到接收器；写Flash `0x7C000`，重启保持 |

### 模组 BOOT 协议

APP 收到 `ENTER_BOOT(0x08)` 后应答成功 ACK，写入持久化 `REQUEST`，待 UART 空闲后软复位。重启后常驻 BOOT 停留在升级模式，指令口仍为业务 UART（921600 8N1），帧格式与本文件 v3 完全一致：

- `GET_STATUS(0x38)`：返回 ACK + `TYPE=0x20 STATUS(8B)`：`mode=5, role=2, ver_major=0, ver_minor=3, ver_patch=0, chunk_max=56, app_valid, layout=1`。APP 的 `GET_STATUS` 首字节是应用 mode（0..2），主机据此区分 BOOT/APP。
- `FW_BEGIN(0x21)`：参数 `total_len:u32 LE + crc32:u32 LE`（8B，标准 CRC32，与v3帧同算法，覆盖按4B补齐0xFF后的完整镜像），仅 ACK；总分片上限由 STATUS 的 `chunk_max` 给出（模组56B，接收器HID48B）。BOOT v0.3.0 起使用 CRC32；旧6B CRC16参数返回 BAD_LENGTH。
- `FW_DATA(0x22)`：参数 `offset:u32 LE + data`，offset 必须顺序且4B对齐，data≤chunk_max且4B对齐；重复相同分片幂等，同 offset 不同内容拒绝。
- `FW_END(0x23)`：无参数；BOOT 复验 Stage 结构/CRC32 并写 READY 记录（元数据记录校验也使用 CRC32），ACK 后自动复位搬运 Stage→APP，再跳新 APP。主机应继续轮询 `GET_STATUS` 直到收到非 mode 5 的 APP 状态。
- `FW_ABORT(0x24)`：无参数；放弃本次传输并清除 BOOT 请求（若 APP 有效则复位回 APP）。
- ACK 载荷固定 `[0x22, req_seq, status]`，status 使用 v3 错误码：0 OK、1 BAD_CRC、2 BAD_LENGTH、4 UNKNOWN_TYPE、7 LINK_UNAVAILABLE（状态/IO拒绝）。

### 接收器USB配置与持久化

`44/45/4F`经主控UART→模组→无线→接收器转发。UART成功ACK仅表示模组已受理；必须继续等待`EVENT(type24)`载荷`05 03 command original_seq status`，匹配原命令和序号。status=0表示接收器已保存Flash并应用USB描述符/发起重枚举，不表示电脑枚举已完成。5=无线确认超时，6=忙，7=断链、持久化或应用失败。模组同一时刻仅受理一条配置事务，原帧无线重试最多3次；后续配置应等待完成事件。

模组在接受`44/45/4F`时同时把对应USB标识写入自身Flash `0x7C000`（默认 `0x3A27/0xFFC1`、`SK32 Wireless`、`3Thihk`）。默认开启配对后自动同步：模组在DONGLE连接/配对完成后，按 `SET_USB_IDS(45)`、`SET_USB_NAME(44)`、`SET_USB_MANUFACTURER(4F)` 顺序自动下发缓存值；接收器对未变化字段只回成功、不重写Flash、不重枚举。`50 SET_USB_AUTO_SYNC` 用于开关该自动同步，不影响DONGLE已连接时手动`44/45/4F`的立即转发。

接收器在主循环处理Flash与USB重枚举，先落盘并回读验证，成功后应用；重复成功请求只回复确认、不重复擦写。名称、厂商名及VID/PID重启时从Flash加载，成功完成后掉电不丢。写Flash期间断电不保证事务原子性；USB重枚举会暂时断开电脑端设备。VID应使用有权使用的编号。

### 模组蓝牙 HID VID/PID

`49` 直接由模组处理，不经无线转发到接收器。参数 4 字节：`VID:uint16 LE、PID:uint16 LE`，均必须非零。模组先擦写 Flash `0x7A000` 记录并回读比对校验，成功后才更新运行期 DIS（Device Information Service `0x180A`）PnP ID 中的 VID/PID 并返回成功 ACK。参数长度错误返回 `BAD_LENGTH`；零 VID/PID 或 Flash 保存/校验失败返回业务拒绝（`LINK_UNAVAILABLE`）。

新值立即对之后的 GATT PnP ID 读取生效；开机时 `ble_init` 在注册 DIS 服务前从 Flash 加载并覆盖默认值，因此掉电/复位后保持。未写入有效记录时使用默认 `0x3A27/0xFFC0`（型号 `LD7_OLED`）。默认值可用同一指令重新写入。

主机通常在配对/枚举时读取 DIS PnP ID 并缓存设备标识；修改后需在主机端删除旧配对并重新配对（必要时重启模组使其重新广播），主机才会以新 VID/PID 识别设备。命令本身不清理已有绑定。

### 编译时间查询

`4A GET_BUILD_TIME` 无参数，ACK 后由模组发送 `2A BUILD_TIME`（固定 8 字节）：`year:uint16 LE, month:uint8, day:uint8, hour:uint8, minute:uint8, second:uint8, reserved:uint8(0)`。数值取自模组 APP 编译时的编译器内置宏 `__DATE__`/`__TIME__`，为编译主机本地时间、不含时区；重新编译并烧录 APP 后更新，运行期不会变化。仅模组 APP 提供该指令，BOOT 与接收器不提供。

### 蓝牙电量上报开关

`4B SET_BLE_BATTERY_REPORT` 参数 1 字节：0=禁止，1=允许（默认 1）。仅抑制模组在 BLE 模式下向主机发送 BAS（Battery Service）Battery Level 通知，不影响 STATUS 中的 `battery_percent` 与 `GET_BATTERY_VOLTAGE`。禁用时清除待发送电量通知；重新启用时若已有有效电量，在 BLE 连接加密后会补发一次。运行期开关，不复位持久化；DONGLE 模式不受该开关影响。参数非 0/1 返回业务拒绝。

### 模组 DIS 制造商名称与产品名称

`4D SET_BLE_MANUFACTURER`、`4E SET_BLE_PRODUCT_NAME` 参数为 0–24 字节可打印 ASCII（`20`–`7E`）。0 字节恢复默认（`NUTWANG` / `LD7_OLED`）；非空但全为空格或含不可打印字符拒绝。模组先擦写 Flash `0x7B000` 的联合身份记录并回读校验，成功后立即更新 GATT DIS Manufacturer Name（`0x2A29`）和 Model Number（`0x2A24`）；开机在注册 DIS 服务前从 Flash 恢复。广播名仍由 `3B SET_BLE_NAME` 单独控制，二者不联动。主机通常在配对时缓存 DIS 名称，修改后需删除旧配对并重新配对才会重新读取。

### 工厂复位

`4C FACTORY_RESET` 无参数，ACK 发送后模组软复位。擦除范围包括模式/名称/GPIO表/电池配置/Dongle绑定/SDK本地绑定/HID CCC/BLE绑定主机/BLE VID-PID/DIS身份/`0x7B000`身份记录/USB标识缓存`0x7C000`，以及 SDK BLE 绑定、远端服务与密钥区，随后恢复出厂默认并复位。主机端旧配对不受模组控制，需在主机端删除后重新扫描配对。

### RF测试

| ID | 指令 | 参数 |
|---|---|---|
| `46` | RF_TEST_START | 5 字节：mode:u8（当前仅1=CW未调制连续波）、channel:u8（BLE射频通道0–39）、power_dbm:int8（-10..10，映射最近支持档位）、duration_ms:u16 LE（100–60000） |
| `47` | RF_TEST_STOP | 0 字节，提前结束 |
| `48` | RF_TEST_GET_STATUS | 0 字节，触发 RF_TEST_STATUS |

收到`46`后模组自动释放报告、清空待发队列、断链、停广播并进入射频测试，主控不需要先发送离线或断开指令。测试独占射频期间拒绝HID/RAW转发。功率实际值取SDK支持档（-10、-4、-1、0、1..10 dBm中最近值）。不接受mode=2，其返回业务拒绝。

`47`或时长到期后，模组停止CW并在UART发送队列空闲后自动软复位，按原持久化模式/通道恢复广播或回连。`47`的ACK表示退出已受理，随后模组会重启；定时到期无ACK，主控等待模组重启后的STATUS。测试模式、频率和功率不写Flash；测试期间突然主控复位/重新上电也回到正常模式。

`29`响应为`state:u8(0 idle/1 active), mode:u8, channel:u8, frequency_mhz:u16 LE, power_dbm:int8, remaining_ms:u16 LE, error:u8`，共9字节。`frequency_mhz`是所选BLE通道的目标频点（37=2402、38=2426、39=2480MHz），不是频谱仪实测频率。频偏、绝对功率与调制指标必须由外部仪器测量。

### 电池自采样

首次使用默认外部输入，周期200ms、分压比1:5.5（编码55）。`41/42`变更成功后立即写入Flash `0x5F000`并回读校验，重启恢复周期、分压比和电量来源；写入失败返回拒绝且保持原运行配置。无有效记录时使用默认值。重启后自采样立即重新测量，电压、原始值和百分比不保存为掉电配置，首次有效采样前显示未知/无效。`41`仅配置；`42=1`启用PD0/AF8、ADC通道7、内部标称1.2V参考的10位采样，`42=0`停止ADC。自采样时拒绝`3A`覆盖；切换来源清除旧采样有效标志并将电量置为未知。非法周期、分压比或来源拒绝且保持原配置。

`28`响应为`source:u8, valid:u8, raw:u16 LE, pin_mv:u16 LE, battery_mv:u16 LE, period_ms:u16 LE, divider_ratio:u16 LE`（倍率×10编码，55表示5.5），共12字节。首次周期采样前、重新配置后或外部模式下`valid=0`且三个电压字段为0；`raw=0`本身可为有效采样。查询读取最近完成的采样，不强制立即转换。

标称换算：`pin_mv=round(raw*1200/1024)`，`battery_mv=round(raw*1200*divider_ratio/10240)`，电池毫伏上限65535。百分比沿用3000–4180mV线性区间，钳位0–100；不新增低电压阈值或低电判断。无论外部输入还是自采样，模组每 50 ms 自动采样 PC2（高有效，充电）与 PD5（低有效，充满），将结果合并到 `battery_state` 的 bit0/bit1；自采样模式不自设 bit2。ADC与DAC标称误差、实板分压比仍需外部仪表校准。

自采样独占PD0：GPIO表已包含PD0时拒绝开启ADC，ADC开启时拒绝GPIO表配置PD0。先移除PD0的普通GPIO表配置再开启。电量策略见[power_manager.c](../../core/module/domain/power_manager.c)，现有8字节STATUS布局不变。

### GPIO 表与快照

每条为 `pin_id, flags, func, role, role_opt`（各 1 字节），`pin_id=port*8+bit`，A0–A7=0–7，B=8–15，C=16–23，D=24–31。

`flags`：bits1:0 为 owner（0=AUTO→CPU、1=CPU、2=PMU）；bit2 为输出方向；bits4:3 为 pull（0=无、1=上拉、2=下拉）；bit5 为初始高电平。使用这些定义值，保留位置 0。

当前领域校验要求 `func=0`（通用 GPIO）、`role=0`、`role_opt=0`；禁止重复引脚，PMU 输出不支持。**PC6 / PC7（SWD）和当前 UART RX / TX 始终锁定**，不能重新配置。**PC2（充电检测）与 PD5（充满检测）由模组固定占用为充电采样输入**，同样不能在 GPIO 表中声明。默认无额外 GPIO。

GPIO_STATE 的 `levels` 与 `valid_mask` 位号均对应 pin_id；只解释 valid_mask 置 1 的位。主控可通过 STATUS.profile_tag 与 GET_PIN_STATE 核实配置效果，再决定是否 COMMIT。Flash 表记录位于偏移 `0x5D000`，镜像 / 记录边界见[整合说明](README.md)。

### EVENT 与错误码

事件载荷为 `event_id, param_len, params`，当前主动上报：

- `01 LINK_STATE_CHANGED`：`params = mode, channel, link_state`（3 字节）；模式/通道/链路状态变化及开机首次状态时上报。
- `02 BATTERY_LOW`：`params = battery_percent, battery_state`（2 字节）；`battery_state` bit2 由 0 变 1 时上报一次，恢复后重新武装。
- `03 CHARGE_CHANGED`：`params = battery_state`（1 字节）；充电/充满位（bit0/bit1，含 PC2/PD5 采样和主控下发）变化时上报。
- `04 PROTOCOL_ERROR`：`params = error_code`（1 字节）。
- `05 USB_CONFIG_RESULT`：`params = command, original_seq, status`（3 字节）。

主动事件在发送队列拥塞时可能被丢弃并重试，业务状态的完整快照仍以 STATUS 为准。

ACK / 协议错误码：`00`=OK、`01`=BAD_CRC、`02`=BAD_LENGTH、`03`=UNSUPPORTED_VERSION、`04`=UNKNOWN_TYPE、`05`=ACK_TIMEOUT、`06`=BUSY、`07`=LINK_UNAVAILABLE。错误名称并非精确业务诊断：当前应用命令业务拒绝可映射为 `07`，HID / RAW 拥塞映射为 `06`。

## ACK、重试与可靠性边界

**成功 ACK 只表示业务已受理，可进入有界队列；不保证无线送达、主机处理或持久化完成。** 不可把 UART ACK 当无线 ACK、刷写成功证明或端到端事务提交。

- ACK 的 `ack_type/ack_seq` 指向原帧；ACK 自身帧头 seq 是模块独立发送序号，不用于关联原帧。
- 入站非 ACK 的已知帧先做接收验证，预留 ACK 槽后才执行业务；无槽则不执行业务，等待发送端重试。
- 当前模块业务处理 COMMAND、HID_INPUT、RAW、HID_OUTPUT；入站 STATUS / EVENT / GPIO_STATE 虽是已知 type，默认分支会拒绝，不应当作可执行控制消息。
- 仅记忆**最近一条成功受理帧**；type、seq、长度及 payload 完全相同才视为重复并返回 OK、不再执行业务。这不是无限历史去重，主控不能依赖长期 exactly-once。
- 模块主动 STATUS / EVENT / GPIO_STATE / HID_OUTPUT / RAW 不等待 ACK；主动 COMMAND 等待 ACK。不能从通用入站 ACK 策略推导所有主动上报都自动重试。
- 模块主动 COMMAND 的 ACK 超时为 120 ms、最多重试 2 次（原始发送外），耗尽后产生 ACK_TIMEOUT 协议错误事件；非 OK ACK 会结束等待，不自动当 BUSY 重发。
- CRC / 版本 / 帧头长度等无法完整验证的帧产生协议错误事件；CRC 已验证但载荷格式不合法的完整帧可按原 type / seq 返回错误 ACK。
- TX 优先级：ACK → EVENT → COMMAND → HID → STATUS，同优先级按 FIFO；有界队列可能拒绝或丢弃低优先级上报。主控遇 BUSY / 超时应有界重试，并结合 STATUS、GPIO 快照或业务侧反馈确认最终状态。

本文为静态源码核实结果，不声称已完成实板 UART、无线链路或掉电持久化验证。
