/* v3 命令台；ACK 仅代表业务受理，不能证明无线送达/持久化；USB 配置另等 EVENT 结果。 */
(function (global) {
  'use strict';
  var F = global.DbgFrame || require('./frame.js');
  var D = global.DbgDecode || require('./decode.js');
  function Commands(link) { this.link = link; }
  function integer(v, min, max, name) {
    if (!Number.isInteger(v) || v < min || v > max) { throw new F.BridgeError(name + '必须 ' + min + '..' + max); }
    return v;
  }
  function le16(v) { return Uint8Array.of(v & 0xFF, (v >>> 8) & 0xFF); }
  function parseHex16(text, label) {
    var s = String(text || '').trim().replace(/^0x/i, '');
    if (!/^[0-9a-f]{1,4}$/i.test(s)) { throw new F.BridgeError(label + '必须为1~4位十六进制'); }
    return parseInt(s, 16);
  }
  function bleText(name, label) {
    if (name === '') { return new Uint8Array(0); }
    return asciiBytes(name, label, 24, false, true);
  }
  function asciiBytes(name, label, max, allowEmpty, rejectAllSpaces) {
    if (typeof name !== 'string') { throw new F.BridgeError(label + '必须为字符串'); }
    if (name.length > max || /[^\x20-\x7E]/.test(name)) {
      throw new F.BridgeError(label + '最多' + max + '字节可打印ASCII');
    }
    if (!allowEmpty && !name.length) { throw new F.BridgeError(label + '不能为空'); }
    if (rejectAllSpaces && !name.trim()) { throw new F.BridgeError(label + '不能全为空格'); }
    return Uint8Array.from(name.split('').map(function (c) { return c.charCodeAt(0); }));
  }
  Commands.prototype._dropEvents = function (type, pred) {
    this.link._eventQ = this.link._eventQ.filter(function (f) {
      return !(f.type === type && (!pred || pred(f)));
    });
  };
  /* 查询类命令：先丢弃排队旧响应，再发命令并等待新事件，避免把周期/历史帧当结果。 */
  Commands.prototype._query = async function (cmd, type, timeoutMs) {
    this._dropEvents(type);
    await this.link.request(cmd);
    return this.link.waitEvent(timeoutMs || 600, type);
  };
  Commands.prototype.getStatus = async function () {
    var fr = await this._query(F.CMD.GET_STATUS, F.TYPE.STATUS);
    var s = D.decodeStatus(fr.payload); s.frame = fr; return s;
  };
  Commands.prototype.setMode = function (mode) { return this.link.request(F.CMD.SET_MODE, Uint8Array.of(integer(mode, 0, 2, '模式'))); };
  Commands.prototype.setChannel = function (channel) { return this.link.request(F.CMD.SET_CHANNEL, Uint8Array.of(integer(channel, 0, 2, 'BLE槽'))); };
  Commands.prototype.setOffline = function (offline) { return this.link.request(F.CMD.SET_OFFLINE, Uint8Array.of(offline ? 1 : 0)); };
  Commands.prototype.setBatteryStatus = function (percent, state) {
    if (typeof state === 'boolean') { state = state ? 1 : 0; }
    return this.link.request(F.CMD.SET_BATTERY_STATUS, Uint8Array.of(
      integer(percent, 0, 100, '电量'), integer(state === undefined ? 0 : state, 0, 7, '电量状态')));
  };
  Commands.prototype.setBattery = function () { return this.setBatteryStatus.apply(this, arguments); };
  Commands.prototype.setBleName = function (name) {
    return this.link.request(F.CMD.SET_BLE_NAME, asciiBytes(name, 'BLE名称', 12, true, false));
  };
  Commands.prototype.setName = function () { return this.setBleName.apply(this, arguments); };
  Commands.prototype.setPinConfig = function (entries) {
    if (!entries || !entries.length || entries.length % 5 || entries.length > 60) { throw new F.BridgeError('引脚配置必须由5B条目组成，最多60B'); }
    return this.link.request(F.CMD.SET_PIN_CONFIG, entries);
  };
  ['reconnect', 'pair', 'clearBonding', 'sleep', 'reset', 'commitPinConfig', 'resetPinConfig', 'enterBoot'].forEach(function (method) {
    var codes = { reconnect: 'RECONNECT', pair: 'PAIR', clearBonding: 'CLEAR_BONDING', sleep: 'SLEEP', reset: 'RESET', commitPinConfig: 'COMMIT_PIN_CONFIG', resetPinConfig: 'RESET_PIN_CONFIG', enterBoot: 'ENTER_BOOT' };
    Commands.prototype[method] = function () {
      if (arguments.length) { throw new F.BridgeError(codes[method] + ' v3 无参数'); }
      return this.link.request(F.CMD[codes[method]]);
    };
  });
  Commands.prototype.getPinState = function () { return this._query(F.CMD.GET_PIN_STATE, F.TYPE.GPIO_STATE); };
  Commands.prototype.configBatterySample = function (periodMs, dividerRatio) {
    integer(periodMs, 20, 60000, '采样周期(ms)');
    integer(dividerRatio, 10, 640, '分压比编码');
    var p = new Uint8Array(4); p.set(le16(periodMs), 0); p.set(le16(dividerRatio), 2);
    return this.link.request(F.CMD.CONFIG_BATTERY_SAMPLE, p);
  };
  Commands.prototype.setBatterySource = function (source) {
    return this.link.request(F.CMD.SET_BATTERY_SOURCE, Uint8Array.of(integer(source, 0, 1, '电池来源')));
  };
  Commands.prototype.getBatteryVoltage = async function () {
    var fr = await this._query(F.CMD.GET_BATTERY_VOLTAGE, F.TYPE.BATTERY_VOLTAGE);
    var v = D.decodeBatteryVoltage(fr.payload); v.frame = fr; return v;
  };
  Commands.prototype.getBuildTime = async function () {
    var fr = await this._query(F.CMD.GET_BUILD_TIME, F.TYPE.BUILD_TIME);
    var b = D.decodeBuildTime(fr.payload); b.frame = fr; return b;
  };
  Commands.prototype._usbConfig = async function (cmd, params) {
    /* 丢弃同命令的历史完成事件；等待原始命令序号匹配的 EVENT(05 03 cmd seq status)。 */
    this._dropEvents(F.TYPE.EVENT, function (f) {
      return f.payload.length === 5 && f.payload[0] === F.EVENT.USB_CONFIG_RESULT && f.payload[2] === cmd;
    });
    var ack = await this.link.request(cmd, params);
    var seq = ack.payload[1];
    var ev = await this.link.waitEvent(8000, F.TYPE.EVENT, function (f) {
      return f.payload.length === 5 && f.payload[0] === F.EVENT.USB_CONFIG_RESULT &&
        f.payload[1] === 3 && f.payload[2] === cmd && f.payload[3] === seq;
    });
    if (ev.payload[4] !== 0) {
      throw new F.BridgeError('接收器USB配置失败：' + F.errCodeName(ev.payload[4]) + '（须等待接收器完成事件）', ev.payload[4]);
    }
    return ev;
  };
  Commands.prototype.setUsbName = function (name) {
    return this._usbConfig(F.CMD.SET_USB_NAME, asciiBytes(name, 'USB产品名', 21, false, true));
  };
  Commands.prototype.setUsbIds = function (vid, pid) {
    integer(vid, 1, 65535, 'VID'); integer(pid, 1, 65535, 'PID');
    var p = new Uint8Array(4); p.set(le16(vid), 0); p.set(le16(pid), 2);
    return this._usbConfig(F.CMD.SET_USB_IDS, p);
  };
  Commands.prototype.setUsbId = function () { return this.setUsbIds.apply(this, arguments); };
  Commands.prototype.setUsbManufacturer = function (name) {
    return this._usbConfig(F.CMD.SET_USB_MANUFACTURER, asciiBytes(name, 'USB厂商名', 21, false, true));
  };
  Commands.prototype.setUsbAutoSync = function (enabled) {
    if (enabled !== 0 && enabled !== 1 && enabled !== false && enabled !== true) {
      throw new F.BridgeError('USB自动同步开关必须为0或1');
    }
    return this.link.request(F.CMD.SET_USB_AUTO_SYNC, Uint8Array.of(enabled ? 1 : 0));
  };
  Commands.prototype.setBleIds = function (vid, pid) {
    integer(vid, 1, 65535, '蓝牙VID'); integer(pid, 1, 65535, '蓝牙PID');
    var p = new Uint8Array(4); p.set(le16(vid), 0); p.set(le16(pid), 2);
    return this.link.request(F.CMD.SET_BLE_IDS, p);
  };
  Commands.prototype.setBleBatteryReport = function (enabled) {
    if (enabled !== 0 && enabled !== 1 && enabled !== false && enabled !== true) {
      throw new F.BridgeError('蓝牙电量上报开关必须为0或1');
    }
    return this.link.request(F.CMD.SET_BLE_BATTERY_REPORT, Uint8Array.of(enabled ? 1 : 0));
  };
  Commands.prototype.factoryReset = function () { return this.link.request(F.CMD.FACTORY_RESET); };
  Commands.prototype.setBleManufacturer = function (name) {
    return this.link.request(F.CMD.SET_BLE_MANUFACTURER, bleText(name, '制造商名称'));
  };
  Commands.prototype.setBleProductName = function (name) {
    return this.link.request(F.CMD.SET_BLE_PRODUCT_NAME, bleText(name, '产品名称'));
  };
  Commands.prototype.rfTestStart = function (mode, channel, powerDbm, durationMs) {
    if (mode !== F.RF_TEST_MODE_CW) { throw new F.BridgeError('射频测试当前仅支持mode=1 CW'); }
    integer(channel, 0, 39, '射频通道'); integer(powerDbm, -10, 10, '发射功率(dBm)');
    integer(durationMs, 100, 60000, '测试时长(ms)');
    return this.link.request(F.CMD.RF_TEST_START,
      Uint8Array.of(mode, channel, powerDbm & 0xFF, durationMs & 0xFF, (durationMs >>> 8) & 0xFF));
  };
  Commands.prototype.rfTestStop = function () { return this.link.request(F.CMD.RF_TEST_STOP); };
  Commands.prototype.getRfTestStatus = async function () {
    var fr = await this._query(F.CMD.RF_TEST_GET_STATUS, F.TYPE.RF_TEST_STATUS);
    var r = D.decodeRfTestStatus(fr.payload); r.frame = fr; return r;
  };
  Commands.prototype.hidReport = function (rid, data) {
    if (!data || F.REPORT_LEN[rid] !== data.length) { throw new F.BridgeError('HID报告ID/长度错误'); }
    var p = new Uint8Array(data.length + 3); p.set([rid, 0, data.length]); p.set(data, 3);
    return this.link.sendFast(F.TYPE.HID_INPUT, p);
  };
  Commands.prototype.hidKeyboard = function (keys, modifier) {
    var p = new Uint8Array(8); p[0] = integer(modifier || 0, 0, 255, '修饰键');
    p.set((keys || []).slice(0, 6), 2); return this.hidReport(1, p);
  };
  Commands.prototype.hidNkro = function (bitmap) { return this.hidReport(2, bitmap); };
  Commands.prototype.hidMouse = function (data) { return this.hidReport(3, data); };
  Commands.prototype.hidConsumer = function (data) { return this.hidReport(4, data); };
  Commands.prototype.hidSystem = function (code) { return this.hidReport(5, Uint8Array.of(integer(code, 0, 255, '系统键'))); };
  Commands.prototype.hidRelease = async function () {
    for (var rid = 1; rid <= 5; rid++) { await this.hidReport(rid, new Uint8Array(F.REPORT_LEN[rid])); }
  };
  Commands.prototype.raw = function (data) {
    if (!data || data.length !== 32) { throw new F.BridgeError('VIA RAW 必须32B，无Report ID前缀'); }
    return this.link.sendFast(F.TYPE.RAW, data);
  };
  Commands.prototype.waitState = function (timeoutMs, pred) { return this.link.waitEvent(timeoutMs || 5000, F.TYPE.STATUS, pred); };
  Commands.prototype.waitConnected = function (timeoutMs) { return this.waitState(timeoutMs || 30000, function (f) { return f.payload[2] === 3; }); };
  var unsupported = ['getVersion', 'getMode', 'getWirelessState', 'getBleSlots', 'getMac', 'ping', 'getDiag', 'hidDiag',
    'setProfile', 'pairStart', 'unpair', 'setTestMode', 'setConfig', 'setReportPeriod', 'setLogLevel', 'setAdvNameMac',
    'setConnInterval', 'setSleepPolicy', 'setHeartbeat', 'sleepCfg', 'nvWrite', 'nvRead',
    'tunnelUsb', 'tunnelBle', 'waitPairResult', 'waitHostPower'];
  unsupported.forEach(function (method) { Commands.prototype[method] = function () { throw new F.BridgeError(method + '：v3 不支持旧命令，请使用当前命令台'); }; });
  function field(key, label, type, def, extra) { return Object.assign({ key: key, label: label, type: type, def: def }, extra || {}); }
  function item(id, label, fields, run, dangerous, desc) {
    return { id: id, label: label, cmd: F.CMD[label], fields: fields, dangerous: !!dangerous,
      desc: desc || ('v3 COMMAND [' + label + '][参数长度][参数]；ACK仅表示受理，不保证无线送达或持久化。'), run: run };
  }
  function decoded(obj) {
    var copy = {};
    Object.keys(obj).forEach(function (k) { if (k !== 'frame') { copy[k] = obj[k]; } });
    return { text: JSON.stringify(copy), frame: obj.frame };
  }
  var ZERO = { reconnect: 'RECONNECT', pair: 'PAIR', clearBonding: 'CLEAR_BONDING', sleep: 'SLEEP',
    enterBoot: 'ENTER_BOOT', reset: 'RESET', commitPinConfig: 'COMMIT_PIN_CONFIG', resetPinConfig: 'RESET_PIN_CONFIG' };
  function zeroItem(method, dangerous) {
    return item(method, ZERO[method], [], function (c) { return c[method](); }, dangerous);
  }
  var items = [
    item('get_status', 'GET_STATUS', [], async function (c) { return decoded(await c.getStatus()); }),
    item('set_mode', 'SET_MODE', [field('mode', '模式', 'select', '0', { options: [['0', '0 BLE'], ['1', '1 DONGLE / 2.4G'], ['2', '2 USB']] })], function (c, v) { return c.setMode(Number(v.mode)); }),
    item('set_channel', 'SET_CHANNEL', [field('channel', 'BLE槽', 'number', '0', { min: 0, max: 2 })], function (c, v) { return c.setChannel(Number(v.channel)); }),
    item('set_offline', 'SET_OFFLINE', [field('offline', '离线', 'checkbox', false)], function (c, v) { return c.setOffline(v.offline); }),
    item('set_battery_status', 'SET_BATTERY_STATUS', [field('percent', '电量', 'number', '100', { min: 0, max: 100 }), field('state', '状态位', 'number', '0', { min: 0, max: 7 })], function (c, v) { return c.setBatteryStatus(Number(v.percent), Number(v.state)); }, false,
      '2B: 电量0..100（不可0xFF）、状态位0..7；仅外部电量输入模式有效，自采样模式会拒绝。'),
    item('set_ble_name', 'SET_BLE_NAME', [field('name', 'BLE名称 ASCII', 'text', '', { maxlength: 12 })], function (c, v) { return c.setBleName(v.name); }, false,
      '0..12字节可打印ASCII；0字节恢复默认名称；是否受理取决于当前BLE后端与链路状态。'),
    zeroItem('reconnect', false),
    zeroItem('pair', false),
    zeroItem('clearBonding', true),
    zeroItem('sleep', false),
    zeroItem('enterBoot', true),
    zeroItem('reset', true),
    item('config_battery_sample', 'CONFIG_BATTERY_SAMPLE', [
      field('periodMs', '采样周期(ms)', 'number', '1000', { min: 20, max: 60000 }),
      field('dividerRatio', '分压比编码', 'number', '55', { min: 10, max: 640 })
    ], function (c, v) { return c.configBatterySample(Number(v.periodMs), Number(v.dividerRatio)); }, false,
      '4B LE: period_ms 20..60000、divider_ratio=分压倍率×10 10..640（55=1:5.5）；写入Flash并回读校验，重启保留。'),
    item('set_battery_source', 'SET_BATTERY_SOURCE', [field('source', '电池来源', 'select', '0', { options: [['0', '0 外部输入'], ['1', '1 模组自采样']] })], function (c, v) { return c.setBatterySource(Number(v.source)); }, false,
      '1B: 0外部输入 / 1模组自采样；自采样占用PD0/ADC，GPIO表占用PD0时拒绝开启；来源写入Flash，重启恢复。'),
    item('get_battery_voltage', 'GET_BATTERY_VOLTAGE', [], async function (c) { return decoded(await c.getBatteryVoltage()); }, false,
      '0B，触发TYPE 0x28（12B）响应；读取最近完成采样，不强制立即转换；valid=0时电压字段为0。'),
    item('get_build_time', 'GET_BUILD_TIME', [], async function (c) { return decoded(await c.getBuildTime()); }, false,
      '0B，触发TYPE 0x2A（8B）响应：year u16 LE、month、day、hour、minute、second、reserved；值为APP编译主机本地时间（__DATE__/__TIME__），无时区信息。'),
    item('set_ble_battery_report', 'SET_BLE_BATTERY_REPORT', [
      field('enabled', '蓝牙电量上报', 'select', '1', { options: [['1', '1 允许上报'], ['0', '0 禁止上报']] })
    ], function (c, v) { return c.setBleBatteryReport(Number(v.enabled)); }, false,
      '1B: 0=禁止、1=允许（默认允许）；仅控制蓝牙模式下向主机发送BAS电量通知，不影响STATUS里的电量字段。运行时开关，复位后恢复默认允许。'),
    item('set_ble_manufacturer', 'SET_BLE_MANUFACTURER', [field('name', '制造商名称 ASCII', 'text', 'NUTWANG', { maxlength: 24 })],
      function (c, v) { return c.setBleManufacturer(v.name); }, false,
      '0..24字节可打印ASCII，空参数恢复默认NUTWANG；写入模组Flash 0x7B000并立即更新DIS Manufacturer Name，重启恢复。主机需删除旧配对重新配对才会重新读取。'),
    item('set_ble_product_name', 'SET_BLE_PRODUCT_NAME', [field('name', '产品/型号名称 ASCII', 'text', 'LD7_OLED', { maxlength: 24 })],
      function (c, v) { return c.setBleProductName(v.name); }, false,
      '0..24字节可打印ASCII，空参数恢复默认LD7_OLED；写入模组Flash 0x7B000并立即更新DIS Model Number，重启恢复。不与SET_BLE_NAME广播名联动。'),
    item('factory_reset', 'FACTORY_RESET', [], async function (c) {
      var fr = await c.factoryReset();
      return { frame: fr, text: '工厂复位已受理；模组将擦除全部配置与绑定并自动复位，主机需删除旧配对后重新配对' };
    }, true,
      '0B；擦除模式/名称/DIS身份/VID-PID/电池配置/GPIO表/CCC/绑定主机地址与BLE绑定区，回到出厂默认并复位；主机端旧配对需自行删除。'),
    item('set_usb_name', 'SET_USB_NAME', [field('name', 'USB产品名 ASCII', 'text', 'SK32 Wireless', { maxlength: 21 })], async function (c, v) {
      var ev = await c.setUsbName(v.name);
      return { frame: ev, text: '接收器已保存并应用USB名称（status=OK）；电脑端枚举完成需另查' };
    }, true,
      '1..21字节可打印ASCII产品名，不能全空格；仅DONGLE已连接时受理。模组同时缓存该值到Flash 0x7C000，配对后自动同步开启时可下发到新接收器。UART ACK后等待EVENT 05 03 44 seq status；status=0表示接收器已保存并应用，重枚举会暂时断开USB。'),
    item('set_usb_ids', 'SET_USB_IDS', [
      field('vid', 'VID(hex)', 'text', '3A27', { maxlength: 6 }),
      field('pid', 'PID(hex)', 'text', 'FFC1', { maxlength: 6 })
    ], async function (c, v) {
      var ev = await c.setUsbIds(parseHex16(v.vid, 'VID'), parseHex16(v.pid, 'PID'));
      return { frame: ev, text: '接收器已保存并应用USB VID/PID（status=OK）；重枚举断开属正常' };
    }, true,
      '4B LE: VID、PID均非零且应使用有权使用的编号；默认3A27/FFC1；仅DONGLE已连接时受理。模组同时缓存该值到Flash 0x7C000。UART ACK后等待EVENT 05 03 45 seq status；status=0才表示接收器保存/应用成功，重枚举会暂时断开USB。'),
    item('set_usb_manufacturer', 'SET_USB_MANUFACTURER', [field('name', 'USB厂商名 ASCII', 'text', '3Thihk', { maxlength: 21 })], async function (c, v) {
      var ev = await c.setUsbManufacturer(v.name);
      return { frame: ev, text: '接收器已保存并应用USB厂商名（status=OK）；电脑端枚举完成需另查' };
    }, true,
      '1..21字节可打印ASCII厂商名，不能全空格；默认3Thihk；仅DONGLE已连接时受理。模组同时缓存该值到Flash 0x7C000。UART ACK后等待EVENT 05 03 4F seq status；status=0表示接收器已写入NV并替换Manufacturer String后重枚举。'),
    item('set_usb_auto_sync', 'SET_USB_AUTO_SYNC', [
      field('enabled', '配对后自动同步USB标识', 'select', '1', { options: [['1', '1 开启（默认）'], ['0', '0 关闭']] })
    ], async function (c, v) {
      var fr = await c.setUsbAutoSync(Number(v.enabled));
      return { frame: fr, text: '模组已保存USB配对后自动同步开关（ACK status=OK）' };
    }, false,
      '1B: 0=关闭、1=开启（默认开启）；控制模组缓存的USB ID、产品名、厂商名是否在配对/连接完成后自动同步到接收器。写入模组Flash 0x7C000，重启保持；手动SET_USB_*在DONGLE已连接时仍立即转发。'),
    item('set_ble_ids', 'SET_BLE_IDS', [
      field('vid', '蓝牙VID(hex)', 'text', '3A27', { maxlength: 6 }),
      field('pid', '蓝牙PID(hex)', 'text', 'FFC0', { maxlength: 6 })
    ], async function (c, v) {
      var fr = await c.setBleIds(parseHex16(v.vid, '蓝牙VID'), parseHex16(v.pid, '蓝牙PID'));
      return { frame: fr, text: '模组已保存并更新BLE DIS PnP ID（ACK status=OK）；电脑需删除旧配对后重新配对才读取新标识' };
    }, true,
      '4B LE: VID、PID均非零且应使用有权使用的编号；写入模组Flash 0x7A000并回读校验，立即更新BLE DIS PnP ID，重启自动恢复。已配对主机需删除旧配对后重新配对才会重新读取新标识。'),
    item('rf_test_start', 'RF_TEST_START', [
      field('mode', '测试模式', 'select', '1', { options: [['1', '1 CW 连续波']] }),
      field('channel', 'Ble通道 0..39', 'number', '37', { min: 0, max: 39 }),
      field('powerDbm', '功率(dBm)', 'number', '6', { min: -10, max: 10 }),
      field('durationMs', '时长(ms)', 'number', '1000', { min: 100, max: 60000 })
    ], async function (c, v) {
      var fr = await c.rfTestStart(Number(v.mode), Number(v.channel), Number(v.powerDbm), Number(v.durationMs));
      return { frame: fr, text: '已受理；模组将断链并独占射频，实际功率取最近支持档；未写Flash，停止或到期后自动复位' };
    }, true,
      '5B: mode=1 CW未调制、channel 0..39、power_dbm(int8) -10..10（映射最近支持档）、duration_ms LE 100..60000。受理后自动释放报告/断链/停广播并独占射频，测试中拒绝HID/RAW；不写Flash，停止或到期后自动软复位恢复原模式。'),
    item('rf_test_stop', 'RF_TEST_STOP', [], async function (c) {
      var fr = await c.rfTestStop();
      return { frame: fr, text: '停止已受理；模组将在UART空闲后自动复位，需等待重启后的STATUS' };
    }, true,
      '0B；停止CW并返回ACK；随后模组在UART发送队列空闲时自动软复位，需等待重启后的STATUS，不要把ACK当作已恢复。'),
    item('rf_test_get_status', 'RF_TEST_GET_STATUS', [], async function (c) { return decoded(await c.getRfTestStatus()); }, false,
      '0B，触发TYPE 0x29（9B）响应：state/mode/channel/frequency_mhz LE/power_dbm(int8)/remaining_ms LE/error；idle时state=0，频率为目标频点不是仪表实测值。'),
    item('set_pin_config', 'SET_PIN_CONFIG', [field('entries', '5B条目 hex', 'hex', '', { maxBytes: 60 })], function (c, v) { return c.setPinConfig(v.entries__bytes); }, true,
      '5B×1..12条: pin_id, flags, func, role, role_opt；当前要求func=0/role=0/role_opt=0，锁定SWD与当前业务UART引脚；仅应用RAM/GPIO，先确认SET成功再COMMIT持久化。'),
    item('get_pin_state', 'GET_PIN_STATE', [], function (c) { return c.getPinState(); }, false,
      '0B，触发TYPE 0x26（8B）响应：levels u32 LE + valid_mask u32 LE，位号pin_id=port*8+bit；只解释valid_mask置1的位。'),
    zeroItem('commitPinConfig', true),
    zeroItem('resetPinConfig', true)
  ];
  var old = unsupported.map(function (method) { return { id: method, label: method, cmd: null, fields: [], unsupported: true,
    desc: 'v3 不支持此旧命令，已禁用；不会发送或伪造成功。', run: function (c) { return c[method](); } }; });
  var api = { Commands: Commands, COMMANDS: [{ name: 'v3 模组命令', items: items }, { name: '旧协议（不支持）', items: old }] };
  global.DbgCommands = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
