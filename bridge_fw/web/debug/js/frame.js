/* 模组 UART v3：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE。 */
(function (global) {
  'use strict';
  var TYPE = {
    STATUS: 0x20, HID_INPUT: 0x21, COMMAND: 0x22, ACK: 0x23, EVENT: 0x24,
    HID_OUTPUT: 0x25, GPIO_STATE: 0x26, RAW: 0x27,
    BATTERY_VOLTAGE: 0x28, RF_TEST_STATUS: 0x29, BUILD_TIME: 0x2A
  };
  /* 兼容旧调用名；协议显示名称以主定义为准。 */
  TYPE.HID = TYPE.HID_INPUT; TYPE.LED = TYPE.HID_OUTPUT; TYPE.GPIO = TYPE.GPIO_STATE;

  var CMD = {
    ENTER_BOOT: 0x08, SET_MODE: 0x31, SET_CHANNEL: 0x32, RECONNECT: 0x33, PAIR: 0x34, CLEAR_BONDING: 0x35,
    SLEEP: 0x36, RESET: 0x37, GET_STATUS: 0x38, SET_OFFLINE: 0x39,
    SET_BATTERY_STATUS: 0x3A, SET_BLE_NAME: 0x3B,
    SET_PIN_CONFIG: 0x3C, COMMIT_PIN_CONFIG: 0x3D, RESET_PIN_CONFIG: 0x3E, GET_PIN_STATE: 0x40,
    CONFIG_BATTERY_SAMPLE: 0x41, SET_BATTERY_SOURCE: 0x42, GET_BATTERY_VOLTAGE: 0x43,
    SET_USB_NAME: 0x44, SET_USB_IDS: 0x45,
    RF_TEST_START: 0x46, RF_TEST_STOP: 0x47, RF_TEST_GET_STATUS: 0x48,
    SET_BLE_IDS: 0x49, GET_BUILD_TIME: 0x4A, SET_BLE_BATTERY_REPORT: 0x4B,
    FACTORY_RESET: 0x4C, SET_BLE_MANUFACTURER: 0x4D, SET_BLE_PRODUCT_NAME: 0x4E,
    SET_USB_MANUFACTURER: 0x4F, SET_USB_AUTO_SYNC: 0x50
  };
  /* 兼容旧调用名；新增代码使用上述协议名称。 */
  CMD.SET_BATTERY = CMD.SET_BATTERY_STATUS; CMD.SET_NAME = CMD.SET_BLE_NAME;
  CMD.SET_USB_ID = CMD.SET_USB_IDS;

  var EVENT = {
    LINK_STATE_CHANGED: 0x01, BATTERY_LOW: 0x02, CHARGE_CHANGED: 0x03,
    PROTOCOL_ERROR: 0x04, USB_CONFIG_RESULT: 0x05
  };
  var MODE = { BLE: 0, DONGLE: 1, USB: 2, '2G4': 1 };
  var MODE_NAMES = { 0: 'BLE', 1: 'DONGLE / 2.4G', 2: 'USB' };
  var RF_TEST_MODE_CW = 1;
  var TYPE_NAMES = {}, CMD_NAMES = {}, EVENT_NAMES = {};
  Object.keys(TYPE).forEach(function (k) { if (!(TYPE[k] in TYPE_NAMES)) { TYPE_NAMES[TYPE[k]] = k; } });
  Object.keys(CMD).forEach(function (k) { if (!(CMD[k] in CMD_NAMES)) { CMD_NAMES[CMD[k]] = k; } });
  Object.keys(EVENT).forEach(function (k) { EVENT_NAMES[EVENT[k]] = k; });
  var ECODE_NAMES = { 0: 'OK', 1: 'BAD_CRC', 2: 'BAD_LENGTH', 3: 'UNSUPPORTED_VERSION',
    4: 'UNKNOWN_TYPE', 5: 'ACK_TIMEOUT', 6: 'BUSY', 7: 'LINK_UNAVAILABLE' };
  function BridgeError(message, code) { this.name = 'BridgeError'; this.message = message; this.code = code === undefined ? null : code; }
  BridgeError.prototype = Object.create(Error.prototype);
  BridgeError.prototype.constructor = BridgeError;
  function BridgeTimeout(message) { this.name = 'BridgeTimeout'; this.message = message || 'timeout'; }
  BridgeTimeout.prototype = Object.create(Error.prototype);
  BridgeTimeout.prototype.constructor = BridgeTimeout;
  function hex2(n) { return (n & 255).toString(16).toUpperCase().padStart(2, '0'); }
  function cmdName(n) { return CMD_NAMES[n] || TYPE_NAMES[n] || EVENT_NAMES[n] || ('0x' + hex2(n)); }
  function crc32(data) {
    var crc = 0xFFFFFFFF;
    for (var i = 0; i < data.length; i++) {
      crc ^= data[i];
      for (var j = 0; j < 8; j++) { crc = (crc >>> 1) ^ ((crc & 1) ? 0xEDB88320 : 0); }
    }
    return (crc ^ 0xFFFFFFFF) >>> 0;
  }
  function u16(p, o) { return (p[o] | (p[o + 1] << 8)) & 0xFFFF; }
  function s8(v) { v &= 0xFF; return v > 0x7F ? v - 0x100 : v; }
  function allPrintable(p) {
    return Array.prototype.every.call(p, function (b) { return b >= 32 && b <= 126; });
  }
  function validPayload(type, p) {
    var n = p.length;
    if (type === TYPE.STATUS || type === TYPE.GPIO_STATE) { return n === 8; }
    if (type === TYPE.ACK) { return n === 3; }
    if (type === TYPE.HID_OUTPUT) { return n === 1; }
    if (type === TYPE.RAW) { return n === 32; }
    if (type === TYPE.BATTERY_VOLTAGE) { return n === 12; }
    if (type === TYPE.RF_TEST_STATUS) { return n === 9; }
    if (type === TYPE.BUILD_TIME) { return n === 8; }
    if (type === TYPE.HID_INPUT) { return n >= 3 && p[1] === 0 && p[2] <= 61 && n === 3 + p[2]; }
    if (type === TYPE.EVENT) { return n >= 2 && n === 2 + p[1]; }
    if (type !== TYPE.COMMAND || n < 2 || n !== p[1] + 2) { return false; }
    var cmd = p[0], size = p[1];
    if (cmd === CMD.SET_MODE || cmd === CMD.SET_CHANNEL || cmd === CMD.SET_OFFLINE) { return size === 1; }
    if (cmd === CMD.SET_BATTERY_STATUS) { return size === 2; }
    if (cmd === CMD.CONFIG_BATTERY_SAMPLE) {
      if (size !== 4) { return false; }
      var periodMs = u16(p, 2), dividerRatio = u16(p, 4);
      return periodMs >= 20 && periodMs <= 60000 && dividerRatio >= 10 && dividerRatio <= 640;
    }
    if (cmd === CMD.SET_BATTERY_SOURCE) { return size === 1 && (p[2] === 0 || p[2] === 1); }
    if (cmd === CMD.SET_USB_NAME || cmd === CMD.SET_USB_MANUFACTURER) {
      return size >= 1 && size <= 21 && allPrintable(p.subarray(2)) &&
        Array.prototype.some.call(p.subarray(2), function (b) { return b !== 32; });
    }
    if (cmd === CMD.SET_USB_IDS || cmd === CMD.SET_BLE_IDS) {
      return size === 4 && u16(p, 2) !== 0 && u16(p, 4) !== 0;
    }
    if (cmd === CMD.SET_USB_AUTO_SYNC) { return size === 1 && (p[2] === 0 || p[2] === 1); }
    if (cmd === CMD.SET_BLE_BATTERY_REPORT) { return size === 1 && (p[2] === 0 || p[2] === 1); }
    if (cmd === CMD.SET_BLE_MANUFACTURER || cmd === CMD.SET_BLE_PRODUCT_NAME) {
      return size <= 24 && allPrintable(p.subarray(2));
    }
    if (cmd === CMD.RF_TEST_START) {
      if (size !== 5) { return false; }
      var mode = p[2], channel = p[3], powerDbm = s8(p[4]), durationMs = u16(p, 5);
      return mode === RF_TEST_MODE_CW && channel < 40 && powerDbm >= -10 && powerDbm <= 10 &&
        durationMs >= 100 && durationMs <= 60000;
    }
    if (cmd === CMD.SET_BLE_NAME) { return size <= 12 && allPrintable(p.subarray(2)); }
    if (cmd === CMD.SET_PIN_CONFIG) { return size > 0 && size % 5 === 0; }
    return [CMD.ENTER_BOOT, CMD.RECONNECT, CMD.PAIR, CMD.CLEAR_BONDING, CMD.SLEEP, CMD.RESET, CMD.GET_STATUS,
      CMD.COMMIT_PIN_CONFIG, CMD.RESET_PIN_CONFIG, CMD.GET_PIN_STATE,
      CMD.GET_BATTERY_VOLTAGE, CMD.RF_TEST_STOP, CMD.RF_TEST_GET_STATUS,
      CMD.GET_BUILD_TIME, CMD.FACTORY_RESET].indexOf(cmd) >= 0 && size === 0;
  }
  function encode(type, seq, payload, legacyPayload) {
    if (legacyPayload !== undefined) {
      if (payload) { throw new BridgeError('v3 不含 FLAGS'); }
      payload = legacyPayload;
    }
    var p = payload || new Uint8Array(0);
    if (!Number.isInteger(type) || !Number.isInteger(seq) || type < 0 || type > 255 || seq < 0 || seq > 255 || p.length > 64) {
      throw new BridgeError('TYPE/SEQ 或载荷越界');
    }
    var out = new Uint8Array(10 + p.length);
    out.set([0xD3, 0x91, 3, type, seq, p.length]); out.set(p, 6);
    new DataView(out.buffer).setUint32(6 + p.length, crc32(out.subarray(2, 6 + p.length)), true);
    return out;
  }
  function Frame(type, seq, payload, legacyPayload) {
    this.type = type; this.cmd = type; this.seq = seq; this.flags = 0;
    this.payload = legacyPayload === undefined ? (payload || new Uint8Array(0)) : legacyPayload;
  }
  Frame.prototype.isAck = function () { return this.type === TYPE.ACK; };
  Frame.prototype.isErr = function () { return this.isAck() && this.payload[2] !== 0; };
  Frame.prototype.isEvent = function () { return this.type !== TYPE.ACK && this.type !== TYPE.COMMAND && this.type !== TYPE.HID_INPUT; };
  Frame.prototype.errCode = function () { return this.isAck() ? this.payload[2] : 0; };
  Frame.prototype.name = function () { return TYPE_NAMES[this.type] || cmdName(this.type); };
  Frame.prototype.hex = function () { return bytesToHex(this.payload); };
  Frame.prototype.kind = function () { return this.isErr() ? 'ERR' : this.isAck() ? 'ACK' : this.isEvent() ? 'EVT' : 'RX'; };
  function Parser(onCrcError) {
    this.buf = []; this.crcErrors = 0; this.frames = 0; this.timeouts = 0; this.invalidPayloads = 0;
    this.lastRx = null; this.onCrcError = onCrcError;
  }
  Parser.prototype.feed = function (data, now) {
    now = now === undefined ? Date.now() : now;
    if (this.buf.length && this.lastRx !== null && now - this.lastRx >= 20) { this.buf = []; this.timeouts++; }
    this.lastRx = now;
    for (var i = 0; i < data.length; i++) { this.buf.push(data[i] & 255); }
    var out = [];
    for (;;) {
      var start = -1;
      for (var k = 0; k + 1 < this.buf.length; k++) { if (this.buf[k] === 0xD3 && this.buf[k + 1] === 0x91) { start = k; break; } }
      if (start < 0) { this.buf = this.buf[this.buf.length - 1] === 0xD3 ? [0xD3] : []; return out; }
      this.buf.splice(0, start);
      if (this.buf.length < 6) { return out; }
      if (this.buf[2] !== 3 || this.buf[5] > 64) { this.buf.shift(); continue; }
      var total = 10 + this.buf[5];
      if (this.buf.length < total) { return out; }
      var raw = Uint8Array.from(this.buf.slice(0, total));
      if (crc32(raw.subarray(2, total - 4)) !== new DataView(raw.buffer).getUint32(total - 4, true)) {
        this.crcErrors++; if (this.onCrcError) { this.onCrcError(raw); } this.buf.shift(); continue;
      }
      var p = raw.slice(6, total - 4);
      if (validPayload(raw[3], p)) { out.push(new Frame(raw[3], raw[4], p)); this.frames++; }
      else { this.invalidPayloads++; }
      this.buf.splice(0, total);
    }
  };
  function hexToBytes(hex) {
    var s = String(hex || '').replace(/[\s,:\-]/g, '');
    if (s.length % 2 || /[^0-9a-f]/i.test(s)) { throw new BridgeError('非法 hex：' + hex); }
    var out = new Uint8Array(s.length / 2);
    for (var i = 0; i < out.length; i++) { out[i] = parseInt(s.substr(i * 2, 2), 16); }
    return out;
  }
  function bytesToHex(bytes, sep) { return Array.prototype.map.call(bytes, hex2).join(sep === undefined ? ' ' : sep); }
  var api = { TYPE: TYPE, TYPE_NAMES: TYPE_NAMES, CMD: CMD, CMD_NAMES: CMD_NAMES,
    EVENT: EVENT, EVENT_NAMES: EVENT_NAMES, MODE: MODE, MODE_NAMES: MODE_NAMES,
    RF_TEST_MODE_CW: RF_TEST_MODE_CW,
    SOF0: 0xD3, SOF1: 0x91, SOF: Uint8Array.of(0xD3, 0x91), VERSION: 3, MAX_PAYLOAD: 64, FRAME_OVERHEAD: 10,
    MAX_BLE_PROFILE: 3, REPORT_LEN: { 1: 8, 2: 31, 3: 4, 4: 2, 5: 1 }, TUNNEL_USB_LEN: 32, TUNNEL_BLE_LEN: 32,
    EVT: { STATE: TYPE.STATUS, LEDS: TYPE.HID_OUTPUT, ERROR: TYPE.EVENT },
    ECODE_NAMES: ECODE_NAMES, cmdName: cmdName, eventName: cmdName,
    modeName: function (m) { return MODE_NAMES[m] || 'INVALID'; },
    errCodeName: function (c) { return ECODE_NAMES[c] || ('status=' + c); },
    bridgeErrName: function (c) { return ECODE_NAMES[c] || ('status=' + c); },
    BridgeError: BridgeError, BridgeTimeout: BridgeTimeout, crc32: crc32, validPayload: validPayload,
    encode: encode, Frame: Frame, Parser: Parser, hexToBytes: hexToBytes, bytesToHex: bytesToHex };
  global.DbgFrame = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
