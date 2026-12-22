/* v3 真实载荷解码；短载荷拒绝，不补造数据。 */
(function (global) {
  'use strict';
  var F = global.DbgFrame || require('./frame.js');
  var LINK_STATE_NAMES = ['IDLE', 'ADVERTISING', 'CONNECTING', 'CONNECTED', 'OFFLINE'];
  var LINK_INTENT_NAMES = ['NONE', 'RECONNECT', 'PAIRING', 'CLEAR_BONDING'];
  function u16(p, o) { return (p[o] | (p[o + 1] << 8)) & 0xFFFF; }
  function u32(p, o) { return (p[o] | (p[o + 1] << 8) | (p[o + 2] << 16) | (p[o + 3] << 24)) >>> 0; }
  function s8(v) { v &= 0xFF; return v > 0x7F ? v - 0x100 : v; }
  function decodeStatus(p) {
    if (p.length !== 8) { throw new F.BridgeError('STATUS必须8B'); }
    var battery = p[4], linkState = p[2], intent = p[6];
    return { mode: p[0], modeName: F.modeName(p[0]), channel: p[1], profile: p[1],
      linkState: linkState, linkStateName: LINK_STATE_NAMES[linkState] || ('INVALID(' + linkState + ')'),
      connected: linkState === 3, led: p[3], battery: battery, batteryUnknown: battery === 0xFF,
      batteryText: battery === 0xFF ? '未知' : (battery + '%'),
      batteryState: p[5], charging: !!(p[5] & 1), full: !!(p[5] & 2), low: !!(p[5] & 4),
      intent: intent, intentName: LINK_INTENT_NAMES[intent] || ('INVALID(' + intent + ')'),
      profileTag: p[7] };
  }
  function decodeLeds(p) {
    if (p.length !== 1) { throw new F.BridgeError('HID_OUTPUT/LED必须1B'); }
    return { mask: p[0], num: !!(p[0] & 1), caps: !!(p[0] & 2), scroll: !!(p[0] & 4),
      charging: !!(p[0] & 0x80), full: !!(p[0] & 0x40) };
  }
  function decodeGpioState(p) {
    if (p.length !== 8) { throw new F.BridgeError('GPIO_STATE必须8B'); }
    var levels = u32(p, 0), validMask = u32(p, 4), pins = [];
    for (var bit = 0; bit < 32; bit++) {
      if ((validMask >>> bit) & 1) {
        pins.push({ id: bit, name: 'P' + 'ABCD'[bit >> 3] + (bit & 7), level: !!((levels >>> bit) & 1) });
      }
    }
    return { levels: levels, validMask: validMask, pins: pins };
  }
  function decodeBatteryVoltage(p) {
    if (p.length !== 12) { throw new F.BridgeError('BATTERY_VOLTAGE必须12B'); }
    var source = p[0], ratio = u16(p, 10);
    return { source: source, sourceName: source === 0 ? '外部输入' : (source === 1 ? '模组自采样' : ('未知(' + source + ')')),
      validRaw: p[1], valid: p[1] !== 0, raw: u16(p, 2), pinMv: u16(p, 4), batteryMv: u16(p, 6),
      periodMs: u16(p, 8), dividerRatio: ratio, dividerText: '1:' + (ratio / 10).toFixed(1) };
  }
  function decodeRfTestStatus(p) {
    if (p.length !== 9) { throw new F.BridgeError('RF_TEST_STATUS必须9B'); }
    return { state: p[0], active: p[0] === 1, mode: p[1], channel: p[2],
      frequencyMhz: u16(p, 3), powerDbm: s8(p[5]), remainingMs: u16(p, 6), error: p[8] };
  }
  function pad2(v) { return String(v).padStart(2, '0'); }
  function hex2(v) { return (v & 255).toString(16).toUpperCase().padStart(2, '0'); }
  function decodeBuildTime(p) {
    if (p.length !== 8) { throw new F.BridgeError('BUILD_TIME必须8B'); }
    var year = u16(p, 0), month = p[2], day = p[3], hour = p[4], minute = p[5], second = p[6];
    if (year < 1 || month < 1 || month > 12 || day < 1 || day > 31 ||
        hour > 23 || minute > 59 || second > 59 || p[7] !== 0) {
      throw new F.BridgeError('BUILD_TIME字段非法');
    }
    return { year: year, month: month, day: day, hour: hour, minute: minute, second: second,
      text: String(year).padStart(4, '0') + '-' + pad2(month) + '-' + pad2(day) + ' ' +
        pad2(hour) + ':' + pad2(minute) + ':' + pad2(second) };
  }
  function decodeEvent(p) {
    if (p.length < 2 || p.length !== 2 + p[1]) { throw new F.BridgeError('EVENT载荷长度错误'); }
    var id = p[0], params = p.subarray(2);
    var out = { id: id, name: F.EVENT_NAMES[id] || ('EVENT_' + id), length: p[1], params: params };
    if (id === F.EVENT.USB_CONFIG_RESULT && p[1] === 3) {
      out.command = params[0]; out.commandName = F.cmdName(params[0]);
      out.commandSeq = params[1]; out.status = params[2]; out.statusName = F.errCodeName(params[2]);
      out.ok = params[2] === 0;
    } else if (id === F.EVENT.PROTOCOL_ERROR && p[1] >= 1) {
      out.errorCode = params[0]; out.errorName = F.errCodeName(params[0]);
    } else if (id === F.EVENT.LINK_STATE_CHANGED && p[1] === 3) {
      out.mode = params[0]; out.modeName = F.modeName(params[0]);
      out.channel = params[1]; out.linkState = params[2];
      out.linkStateName = LINK_STATE_NAMES[params[2]] || ('INVALID(' + params[2] + ')');
    } else if (id === F.EVENT.BATTERY_LOW && p[1] === 2) {
      out.batteryPercent = params[0]; out.batteryState = params[1];
    } else if (id === F.EVENT.CHARGE_CHANGED && p[1] === 1) {
      out.batteryState = params[0];
      out.charging = !!(params[0] & 1); out.full = !!(params[0] & 2);
    }
    return out;
  }
  function summarize(fr) {
    var p = fr.payload;
    if (fr.type === F.TYPE.STATUS) {
      var s = decodeStatus(p);
      return s.modeName + ' 槽=' + s.channel + ' state=' + s.linkStateName + ' 电量=' + s.batteryText +
        ' 意图=' + s.intentName + ' tag=0x' + p[7].toString(16).toUpperCase().padStart(2, '0');
    }
    if (fr.type === F.TYPE.ACK) { return '确认 TYPE=' + F.cmdName(p[0]) + ' seq=' + p[1] + ' ' + F.errCodeName(p[2]) + '（仅受理）'; }
    if (fr.type === F.TYPE.COMMAND) { return F.cmdName(p[0]) + ' 参数长度=' + p[1] + ' 参数=' + F.bytesToHex(p.subarray(2)); }
    if (fr.type === F.TYPE.RAW) { return 'VIA RAW 32B（通路由当前STATUS/设备确认）'; }
    if (fr.type === F.TYPE.HID_INPUT) { return 'RID=' + p[0] + ' flags=' + p[1] + ' len=' + p[2]; }
    if (fr.type === F.TYPE.HID_OUTPUT) {
      var l = decodeLeds(p);
      return 'HID_OUTPUT Num=' + (l.num ? 1 : 0) + ' Caps=' + (l.caps ? 1 : 0) +
        ' Scroll=' + (l.scroll ? 1 : 0) + ' 充电=' + (l.charging ? 1 : 0) + ' 充满=' + (l.full ? 1 : 0);
    }
    if (fr.type === F.TYPE.GPIO_STATE) {
      var g = decodeGpioState(p);
      return 'GPIO valid=0x' + g.validMask.toString(16).toUpperCase() + ' levels=0x' + g.levels.toString(16).toUpperCase();
    }
    if (fr.type === F.TYPE.BATTERY_VOLTAGE) {
      var b = decodeBatteryVoltage(p);
      return '电量电压 ' + b.sourceName + ' 有效=' + (b.valid ? 1 : 0) + ' raw=' + b.raw +
        ' pin=' + b.pinMv + 'mV 电池=' + b.batteryMv + 'mV 周期=' + b.periodMs + 'ms 分压=' + b.dividerText;
    }
    if (fr.type === F.TYPE.RF_TEST_STATUS) {
      var r = decodeRfTestStatus(p);
      if (!r.active) { return 'RF_TEST idle state=' + r.state + ' error=' + r.error; }
      return 'RF_TEST active mode=' + r.mode + ' 通道=' + r.channel + ' ' + r.frequencyMhz +
        'MHz ' + r.powerDbm + 'dBm 剩余=' + r.remainingMs + 'ms';
    }
    if (fr.type === F.TYPE.BUILD_TIME) {
      return '编译时间 ' + decodeBuildTime(p).text;
    }
    if (fr.type === F.TYPE.EVENT) {
      var e = decodeEvent(p);
      if (e.id === F.EVENT.USB_CONFIG_RESULT && e.length === 3) {
        return 'EVENT USB_CONFIG_RESULT cmd=' + e.commandName + ' seq=' + e.commandSeq + ' ' + e.statusName;
      }
      if (e.id === F.EVENT.PROTOCOL_ERROR && e.length >= 1) {
        return 'EVENT PROTOCOL_ERROR ' + e.errorName;
      }
      if (e.id === F.EVENT.LINK_STATE_CHANGED && e.length === 3) {
        return 'EVENT LINK_STATE_CHANGED ' + e.modeName + ' 槽=' + e.channel + ' state=' + e.linkStateName;
      }
      if (e.id === F.EVENT.BATTERY_LOW && e.length === 2) {
        return 'EVENT BATTERY_LOW 电量=' + (e.batteryPercent === 0xFF ? '未知' : (e.batteryPercent + '%')) +
          ' state=0x' + hex2(e.batteryState);
      }
      if (e.id === F.EVENT.CHARGE_CHANGED && e.length === 1) {
        return 'EVENT CHARGE_CHANGED state=0x' + hex2(e.batteryState) +
          ' 充电=' + (e.charging ? 1 : 0) + ' 充满=' + (e.full ? 1 : 0);
      }
      return 'EVENT ' + e.name + ' 参数=' + F.bytesToHex(e.params);
    }
    return F.bytesToHex(p);
  }
  var api = { LINK_STATE_NAMES: LINK_STATE_NAMES, LINK_INTENT_NAMES: LINK_INTENT_NAMES,
    decodeStatus: decodeStatus, decodeState: decodeStatus, decodeLeds: decodeLeds,
    decodeGpioState: decodeGpioState, decodeBatteryVoltage: decodeBatteryVoltage,
    decodeRfTestStatus: decodeRfTestStatus, decodeBuildTime: decodeBuildTime,
    decodeEvent: decodeEvent, summarize: summarize };
  global.DbgDecode = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
