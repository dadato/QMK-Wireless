/* BOOT v3 帧：D3 91 03 TYPE SEQ LEN PAYLOAD CRC32_LE（与模组指令帧一致）。
 * 请求 TYPE=22 COMMAND，载荷 [cmd,param_len,params]；
 * 应答 TYPE=23 ACK，载荷 [22,req_seq,status]；查询另回 TYPE=20 STATUS(8B)。
 */
(function (global) {
  'use strict';

  var SOF0 = 0xD3;
  var SOF1 = 0x91;
  var VERSION = 3;
  var MAX_PAYLOAD = 64;
  var FRAME_OVERHEAD = 10;
  var TYPE = { STATUS: 0x20, COMMAND: 0x22, ACK: 0x23 };
  var CMD = {
    GET_STATUS: 0x38,
    ENTER_BOOT: 0x08,
    FW_BEGIN: 0x21,
    FW_DATA: 0x22,
    FW_END: 0x23,
    FW_ABORT: 0x24
  };
  var CMD_NAMES = {
    0x08: 'ENTER_BOOT', 0x21: 'FW_BEGIN', 0x22: 'FW_DATA', 0x23: 'FW_END',
    0x24: 'FW_ABORT', 0x38: 'GET_STATUS',
    0x20: 'STATUS', 0x22: 'COMMAND', 0x23: 'ACK'
  };
  var ECODE = {
    0: 'OK', 1: 'BAD_CRC', 2: 'BAD_LENGTH', 3: 'UNSUPPORTED_VERSION',
    4: 'UNKNOWN_TYPE', 5: 'ACK_TIMEOUT', 6: 'BUSY', 7: 'LINK_UNAVAILABLE'
  };
  var BOOT_MODE = 5;
  var MIN_VERSION_CODE = 0x000300; /* v0.3.0 起 FW_BEGIN 使用 CRC32(8B参数) */
  var ROLE_DONGLE = 1;
  var ROLE_MODULE = 2;
  var ROLE_NAMES = { 1: '接收器 Dongle', 2: '模组 Module' };

  function OtaError(message, code) {
    this.name = 'OtaError';
    this.message = message;
    this.code = (code === undefined) ? null : code;
    if (Error.captureStackTrace) { Error.captureStackTrace(this, OtaError); }
  }
  OtaError.prototype = Object.create(Error.prototype);
  OtaError.prototype.constructor = OtaError;

  function OtaTimeout(message) {
    this.name = 'OtaTimeout';
    this.message = message || 'timeout';
    if (Error.captureStackTrace) { Error.captureStackTrace(this, OtaTimeout); }
  }
  OtaTimeout.prototype = Object.create(Error.prototype);
  OtaTimeout.prototype.constructor = OtaTimeout;

  function cmdName(cmd) { return CMD_NAMES[cmd] || ('0x' + (cmd & 0xFF).toString(16).toUpperCase().padStart(2, '0')); }
  function errCodeName(code) { return ECODE[code] || ('status=' + code); }
  function crc32(data) {
    var crc = 0xFFFFFFFF;
    for (var i = 0; i < data.length; i++) {
      crc ^= data[i];
      for (var j = 0; j < 8; j++) { crc = (crc >>> 1) ^ ((crc & 1) ? 0xEDB88320 : 0); }
    }
    return (crc ^ 0xFFFFFFFF) >>> 0;
  }

  function encode(type, seq, payload) {
    var p = payload || new Uint8Array(0);
    if (p.length > MAX_PAYLOAD) {
      throw new OtaError('payload ' + p.length + 'B 超过上限 ' + MAX_PAYLOAD + 'B');
    }
    var out = new Uint8Array(FRAME_OVERHEAD + p.length);
    out[0] = SOF0; out[1] = SOF1; out[2] = VERSION; out[3] = type & 0xFF;
    out[4] = seq & 0xFF; out[5] = p.length;
    out.set(p, 6);
    new DataView(out.buffer).setUint32(6 + p.length, crc32(out.subarray(2, 6 + p.length)), true);
    return out;
  }

  function buildCommand(cmd, params) {
    var p = params || new Uint8Array(0);
    var out = new Uint8Array(2 + p.length);
    out[0] = cmd; out[1] = p.length; out.set(p, 2);
    return out;
  }

  function Frame(type, seq, payload) {
    this.type = type;
    this.cmd = type;
    this.seq = seq;
    this.payload = payload || new Uint8Array(0);
  }
  Frame.prototype.isAck = function () { return this.type === TYPE.ACK; };
  Frame.prototype.isErr = function () { return this.isAck() && this.payload.length === 3 && this.payload[2] !== 0; };
  Frame.prototype.errCode = function () { return this.payload.length === 3 ? this.payload[2] : 0; };
  Frame.prototype.name = function () { return cmdName(this.type); };
  Frame.prototype.hex = function () {
    return Array.prototype.map.call(this.payload, function (b) {
      return b.toString(16).toUpperCase().padStart(2, '0');
    }).join(' ');
  };

  /** 增量解析器：只在 CRC32 正确且版本/长度合法时产出帧。 */
  function Parser() {
    this.buf = [];
    this.crcErrors = 0;
    this.frames = 0;
  }
  Parser.prototype.feed = function (data) {
    var out = [];
    for (var i = 0; i < data.length; i++) { this.buf.push(data[i] & 0xFF); }
    for (;;) {
      var start = -1;
      for (var k = 0; k + 1 < this.buf.length; k++) {
        if (this.buf[k] === SOF0 && this.buf[k + 1] === SOF1) { start = k; break; }
      }
      if (start < 0) {
        this.buf = (this.buf.length && this.buf[this.buf.length - 1] === SOF0) ? [SOF0] : [];
        return out;
      }
      if (start > 0) { this.buf.splice(0, start); }
      if (this.buf.length < 6) { return out; }
      if (this.buf[2] !== VERSION || this.buf[5] > MAX_PAYLOAD) { this.buf.shift(); continue; }
      var total = FRAME_OVERHEAD + this.buf[5];
      if (this.buf.length < total) { return out; }
      var raw = Uint8Array.from(this.buf.slice(0, total));
      var body = raw.subarray(2, 6 + raw[5]);
      if (crc32(body) !== new DataView(raw.buffer).getUint32(6 + raw[5], true)) {
        this.crcErrors++; this.buf.shift(); continue;
      }
      out.push(new Frame(raw[3], raw[4], raw.slice(6, 6 + raw[5])));
      this.frames++;
      this.buf.splice(0, total);
    }
  };

  function parseBootStatus(payload) {
    if (payload.length !== 8) { throw new OtaError('BOOT STATUS 必须 8B'); }
    if (payload[0] !== BOOT_MODE) { throw new OtaError('设备不在 BOOT 模式（mode=' + payload[0] + '）'); }
    return {
      mode: payload[0], role: payload[1],
      roleName: ROLE_NAMES[payload[1]] || ('未知角色(' + payload[1] + ')'),
      version: payload[2] + '.' + payload[3] + '.' + payload[4],
      versionCode: ((payload[2] << 16) | (payload[3] << 8) | payload[4]) >>> 0,
      chunkMax: payload[5], appValid: payload[6] !== 0, layoutVersion: payload[7]
    };
  }

  var api = {
    SOF0: SOF0, SOF1: SOF1, SOF: Uint8Array.of(SOF0, SOF1), VERSION: VERSION,
    MAX_PAYLOAD: MAX_PAYLOAD, FRAME_OVERHEAD: FRAME_OVERHEAD,
    TYPE: TYPE, CMD: CMD, CMD_NAMES: CMD_NAMES, ECODE: ECODE,
    BOOT_MODE: BOOT_MODE, MIN_VERSION_CODE: MIN_VERSION_CODE,
    ROLE_DONGLE: ROLE_DONGLE, ROLE_MODULE: ROLE_MODULE, ROLE_NAMES: ROLE_NAMES,
    cmdName: cmdName, errCodeName: errCodeName, crc32: crc32, encode: encode,
    buildCommand: buildCommand, parseBootStatus: parseBootStatus,
    OtaError: OtaError, OtaTimeout: OtaTimeout, Frame: Frame, Parser: Parser
  };
  global.OtaFrame = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
