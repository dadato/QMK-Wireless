/* 模组 FR2012A BOOT：WebSerial 921600 8N1，v3 COMMAND/ACK/STATUS。
 * 流程：确认APP/BOOT → ENTER_BOOT(0x08) → 等BOOT(STATUS mode=5) → FW_BEGIN/DATA/END → 等新APP STATUS。
 */
(function (global) {
  'use strict';

  var F = global.OtaFrame;
  var CMD = F.CMD;
  var OtaError = F.OtaError;
  var OtaTimeout = F.OtaTimeout;
  var BAUD = 921600;
  var MIN_GAP_MS = 5;
  var CHUNK_MAX = 56;
  var MAX_IMAGE = 176 * 1024;       /* 文件准备上限；按BOOT角色在flash()内再校验 */
  var MODULE_MAX_IMAGE = 160 * 1024;
  var DONGLE_MAX_IMAGE = 176 * 1024;

  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

  function SerialOta(opts) {
    opts = opts || {};
    this.log = opts.log || function () {};
    this.onProgress = opts.onProgress || function () {};
    this.onDisconnect = opts.onDisconnect || function () {};
    this.baud = (opts.baud === undefined) ? BAUD : Number(opts.baud);
    if (!Number.isInteger(this.baud) || this.baud <= 0 || this.baud > BAUD) {
      throw new OtaError('本轮串口波特率必须在 1..921600 范围内');
    }
    this.port = null;
    this.reader = null;
    this.writer = null;
    this.parser = new F.Parser();
    this.pending = null;
    this._statusQ = [];
    this._statusWaiter = null;
    this.seq = 0;
    this.lastTx = 0;
    this.closed = true;
    this.closing = false;
    this.abortRequested = false;
    this._rxTask = null;
    this.bootInfo = null;
  }

  SerialOta.isSupported = function () {
    return typeof navigator !== 'undefined' && 'serial' in navigator;
  };

  SerialOta.prototype.connect = async function (port) {
    if (!SerialOta.isSupported()) { throw new OtaError('当前浏览器不支持 WebSerial'); }
    var p = port || (await navigator.serial.requestPort());
    try { if (p.readable || p.writable) { await p.close(); } } catch (e) { /* already closed */ }
    await p.open({ baudRate: this.baud, dataBits: 8, stopBits: 1, parity: 'none', flowControl: 'none' });
    this.port = p;
    this.closed = false;
    this.closing = false;
    this.abortRequested = false;
    this.writer = p.writable.getWriter();
    this.reader = p.readable.getReader();
    this.parser = new F.Parser();
    this._rxTask = this._rxLoop();
    return p;
  };

  SerialOta.prototype.close = async function () {
    if (this.closing) { return; }
    this.closing = true;
    this.closed = true;
    this._rejectPending(new OtaError('串口已关闭'));
    this._clearStatusWaiter(new OtaError('串口已关闭'));
    try { if (this.reader) { await this.reader.cancel(); } } catch (e) { /* ignore */ }
    try { if (this.reader) { this.reader.releaseLock(); } } catch (e) { /* ignore */ }
    try { if (this.writer) { this.writer.abort('close'); } } catch (e) { /* ignore */ }
    try { if (this.writer) { this.writer.releaseLock(); } } catch (e) { /* ignore */ }
    this.reader = null;
    this.writer = null;
    try { if (this.port) { await this.port.close(); } } catch (e) { /* ignore */ }
    this.port = null;
    this.closing = false;
  };

  SerialOta.prototype.isConnected = function () { return !this.closed && !!this.port; };

  SerialOta.prototype._nextSeq = function () {
    this.seq = (this.seq + 1) & 0xFF;
    return this.seq;
  };
  SerialOta.prototype._rejectPending = function (err) {
    var p = this.pending;
    this.pending = null;
    if (p) { clearTimeout(p.timer); p.reject(err); }
  };
  SerialOta.prototype._clearStatusWaiter = function (err) {
    var w = this._statusWaiter;
    this._statusWaiter = null;
    if (w) { clearTimeout(w.timer); w.reject(err); }
  };

  SerialOta.prototype._writeRaw = async function (raw) {
    if (this.closed || !this.writer) { throw new OtaError('串口已关闭'); }
    var wireMs = raw.length * 10 / this.baud * 1000;
    var need = Math.max(MIN_GAP_MS, wireMs + 0.5);
    var wait = need - (performance.now() - this.lastTx);
    if (wait > 0) { await sleep(wait); }
    await this.writer.write(raw);
    this.lastTx = performance.now();
  };

  SerialOta.prototype._rxLoop = async function () {
    while (!this.closed) {
      var res;
      try { res = await this.reader.read(); }
      catch (e) {
        if (!this.closed) {
          this.log('ERR', '串口读取中断：' + e.message);
          this._teardown();
        }
        return;
      }
      if (res.done) { break; }
      if (!res.value || !res.value.length) { continue; }
      var frames = this.parser.feed(res.value);
      for (var i = 0; i < frames.length; i++) { this._handleFrame(frames[i]); }
    }
    if (!this.closed) { this._teardown(); }
  };

  SerialOta.prototype._teardown = function () {
    if (this.closed) { return; }
    this.closed = true;
    this._rejectPending(new OtaError('设备已断开'));
    this._clearStatusWaiter(new OtaError('设备已断开'));
    this.onDisconnect();
  };

  SerialOta.prototype._handleFrame = function (fr) {
    if (fr.type === F.TYPE.ACK && fr.payload.length === 3) {
      var p = this.pending;
      if (!p || fr.payload[0] !== F.TYPE.COMMAND || fr.payload[1] !== p.seq) { return; }
      if (fr.payload[2] !== 0) {
        this._rejectPending(new OtaError('BOOT/APP 返回错误：' + F.errCodeName(fr.payload[2]), fr.payload[2]));
        return;
      }
      p.gotAck = true;
      if (!p.wantStatus) {
        clearTimeout(p.timer);
        this.pending = null;
        p.resolve(fr);
      }
      return;
    }
    if (fr.type === F.TYPE.STATUS && fr.payload.length === 8) {
      var w = this._statusWaiter;
      if (w) {
        this._statusWaiter = null;
        clearTimeout(w.timer);
        w.resolve(fr);
      } else {
        this._statusQ.push(fr);
        if (this._statusQ.length > 16) { this._statusQ.shift(); }
      }
    }
  };

  SerialOta.prototype.request = async function (cmd, params, timeoutMs, retries) {
    if (this.pending) { throw new OtaError('已有串口请求在等待应答'); }
    timeoutMs = timeoutMs || 800;
    retries = (retries === undefined) ? 1 : retries;
    var seq = this._nextSeq();
    var body = F.buildCommand(cmd, params || new Uint8Array(0));
    var raw = F.encode(F.TYPE.COMMAND, seq, body);
    var lastErr = null;
    for (var attempt = 0; attempt <= retries; attempt++) {
      var self = this;
      var reply = new Promise(function (resolve, reject) {
        var p = { seq: seq, wantStatus: false, gotAck: false, resolve: resolve, reject: reject };
        p.timer = setTimeout(function () {
          if (self.pending === p) { self._rejectPending(new OtaTimeout('等待 ' + F.cmdName(cmd) + ' ACK 超时')); }
        }, timeoutMs);
        self.pending = p;
      });
      reply.catch(function () {});
      try {
        try { await this._writeRaw(raw); }
        catch (writeErr) { this._rejectPending(writeErr); throw writeErr; }
        return await reply;
      } catch (e) {
        lastErr = e;
        if (!(e instanceof OtaTimeout) || attempt === retries) { throw e; }
        this.log('WARN', F.cmdName(cmd) + ' 无ACK，重发同序号 seq=' + seq);
      }
    }
    throw lastErr || new OtaTimeout('请求失败');
  };

  SerialOta.prototype._takeStatus = function (timeoutMs) {
    if (this._statusQ.length) { return Promise.resolve(this._statusQ.shift()); }
    var self = this;
    return new Promise(function (resolve, reject) {
      var w = {
        resolve: resolve, reject: reject,
        timer: setTimeout(function () {
          if (self._statusWaiter === w) {
            self._statusWaiter = null;
            reject(new OtaTimeout('等待 STATUS 超时'));
          }
        }, timeoutMs || 800)
      };
      self._statusWaiter = w;
    });
  };

  SerialOta.prototype.parseStatus = function (payload) {
    if (payload[0] === F.BOOT_MODE) {
      var b = F.parseBootStatus(payload);
      b.boot = true;
      return b;
    }
    return {
      boot: false, mode: payload[0], channel: payload[1], linkState: payload[2],
      led: payload[3], battery: payload[4], batteryState: payload[5],
      intent: payload[6], profileTag: payload[7]
    };
  };

  SerialOta.prototype.getStatus = async function (timeoutMs, retries) {
    this._statusQ = [];
    await this.request(CMD.GET_STATUS, null, timeoutMs || 800, retries === undefined ? 1 : retries);
    var fr = await this._takeStatus((timeoutMs || 800) + 400);
    return this.parseStatus(fr.payload);
  };

  /** 确保模组处于 BOOT：已在 BOOT 直接返回；APP 中则发 ENTER_BOOT 并轮询确认。 */
  SerialOta.prototype.enterBoot = async function (timeoutMs) {
    var st = null;
    try { st = await this.getStatus(800, 1); } catch (e) { st = null; }
    if (st && st.boot) {
      if (st.role !== F.ROLE_MODULE) { throw new OtaError('当前BOOT不是模组角色（role=' + st.role + '）'); }
      if (st.versionCode < F.MIN_VERSION_CODE) {
        throw new OtaError('BOOT v' + st.version + ' 仅支持CRC16；请先用ROM烧录v0.3.0及以上BOOT');
      }
      if (!st.chunkMax || st.chunkMax % 4 || st.chunkMax > CHUNK_MAX) {
        throw new OtaError('BOOT 分片长度非法：' + st.chunkMax);
      }
      this.bootInfo = st;
      this.log('INFO', '模组已在 BOOT，版本 ' + st.version + '，分片 ' + st.chunkMax + 'B');
      return st;
    }
    try {
      await this.request(CMD.ENTER_BOOT, null, 1200, 1);
      this.log('OK', 'ENTER_BOOT 已受理，等待模组复位进入 BOOT…');
    } catch (e) {
      this.log('WARN', 'ENTER_BOOT 未取得ACK：' + e.message);
    }
    var deadline = performance.now() + (timeoutMs || 8000);
    while (performance.now() < deadline) {
      await sleep(300);
      try {
        var s = await this.getStatus(500, 0);
        if (s.boot) {
          if (s.role !== F.ROLE_MODULE) { throw new OtaError('当前BOOT不是模组角色（role=' + s.role + '）'); }
          if (s.versionCode < F.MIN_VERSION_CODE) {
            throw new OtaError('BOOT v' + s.version + ' 仅支持CRC16；请先用ROM烧录v0.3.0及以上BOOT');
          }
          if (!s.chunkMax || s.chunkMax % 4 || s.chunkMax > CHUNK_MAX) {
            throw new OtaError('BOOT 分片长度非法：' + s.chunkMax);
          }
          this.bootInfo = s;
          this.log('OK', '已进入模组 BOOT，版本 ' + s.version + '，分片 ' + s.chunkMax + 'B');
          return s;
        }
      } catch (e) { /* 复位/初始化中，继续轮询 */ }
    }
    throw new OtaError('未能进入模组 BOOT：ENTER_BOOT 后 STATUS 始终非 mode=5');
  };

  SerialOta.prototype.fwBegin = async function (totalLen, crc) {
    var a = new Uint8Array(8);
    var view = new DataView(a.buffer);
    view.setUint32(0, totalLen, true);
    view.setUint32(4, crc >>> 0, true);
    await this.request(CMD.FW_BEGIN, a, 1500, 2);
    return this.bootInfo ? this.bootInfo.chunkMax : 0;
  };

  SerialOta.prototype.fwData = async function (offset, data) {
    var chunk = this.bootInfo ? this.bootInfo.chunkMax : CHUNK_MAX;
    if (!Number.isInteger(offset) || offset < 0 || offset % 4 || !data.length ||
        data.length > chunk || data.length % 4) {
      throw new OtaError('FW_DATA 偏移/长度错误');
    }
    var a = new Uint8Array(4 + data.length);
    new DataView(a.buffer).setUint32(0, offset, true);
    a.set(data, 4);
    await this.request(CMD.FW_DATA, a, 1500, 4);
  };

  SerialOta.prototype.fwEnd = async function () {
    await this.request(CMD.FW_END, null, 2000, 0);
  };
  SerialOta.prototype.fwAbort = async function () {
    try { await this.request(CMD.FW_ABORT, null, 1000, 0); } catch (e) { /* ignore */ }
  };

  SerialOta.prototype.waitForApp = async function (timeoutMs) {
    var deadline = performance.now() + (timeoutMs || 8000);
    await sleep(500);
    while (performance.now() < deadline) {
      try {
        var s = await this.getStatus(700, 0);
        if (!s.boot) {
          this.log('OK', '新 APP 已应答 STATUS（mode=' + s.mode + '），升级完成');
          return s;
        }
      } catch (e) { /* 搬运/启动中 */ }
      await sleep(300);
    }
    throw new OtaError('FW_END 后未等到新 APP STATUS；请检查设备及固件');
  };

  SerialOta.prepare = function (raw) {
    if (!raw || !raw.length || raw.length > MAX_IMAGE) {
      throw new OtaError('镜像必须非空且不超过176KiB（180224B）');
    }
    var total = Math.ceil(raw.length / 4) * 4;
    var data = new Uint8Array(total);
    data.fill(0xFF); data.set(raw);
    return { raw: raw, data: data, rawLen: raw.length, total: total, crc: F.crc32(data) };
  };

  SerialOta.prototype.flash = async function (raw, opts) {
    opts = opts || {};
    var prepared = SerialOta.prepare(raw);
    this.abortRequested = false;
    var info = await this.enterBoot();
    var max = info.role === F.ROLE_MODULE ? MODULE_MAX_IMAGE : DONGLE_MAX_IMAGE;
    if (prepared.total > max) {
      throw new OtaError('镜像 ' + prepared.total + 'B 超过当前角色 BOOT 上限 ' + max + 'B');
    }
    this.log('INFO', '镜像 原始 ' + prepared.rawLen + 'B → 补齐 ' + prepared.total +
      'B，CRC32 0x' + prepared.crc.toString(16).toUpperCase().padStart(8, '0'));
    var chunk = await this.fwBegin(prepared.total, prepared.crc);
    if (!chunk) { throw new OtaError('FW_BEGIN 被拒绝'); }
    var n = opts.chunk || chunk;
    n -= n % 4;
    if (n <= 0) { n = 4; }
    if (n > chunk) { n = chunk; }
    this.log('OK', 'FW_BEGIN 通过，分片 ' + n + 'B，共 ' + Math.ceil(prepared.total / n) + ' 帧');
    for (var off = 0; off < prepared.total; off += n) {
      if (this.abortRequested) {
        await this.fwAbort();
        throw new OtaError('用户已中止升级');
      }
      await this.fwData(off, prepared.data.subarray(off, Math.min(off + n, prepared.total)));
      this.onProgress(Math.min(off + n, prepared.total), prepared.total);
    }
    this.log('INFO', '数据发送完毕，发送 FW_END 校验并搬运');
    await this.fwEnd();
    this.log('OK', 'FW_END 已确认，等待 BOOT 搬运并启动新 APP');
    var app = await this.waitForApp(10000);
    return { prepared: prepared, appStatus: app, bootInfo: info };
  };

  SerialOta.prototype.abort = function () { this.abortRequested = true; };

  var api = { SerialOta: SerialOta, BAUD: BAUD, CHUNK_MAX: CHUNK_MAX,
    MAX_IMAGE: MAX_IMAGE, MODULE_MAX_IMAGE: MODULE_MAX_IMAGE, DONGLE_MAX_IMAGE: DONGLE_MAX_IMAGE };
  global.OtaSerial = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
