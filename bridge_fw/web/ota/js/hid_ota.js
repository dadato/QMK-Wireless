/* 接收器 FR2012A BOOT：EP4，FF01/usage 1，64B报告内承载 v3 COMMAND/ACK/STATUS。
 * 帧结构与模组指令一致；APP 的 VIA EP3 不支持 OTA。 */
(function (global) {
  'use strict';

  var F = global.OtaFrame;
  var OtaError = F.OtaError;
  var OtaTimeout = F.OtaTimeout;
  var USAGE_PAGE = 0xFF01;
  var REPORT_LEN = 64;
  var MAX_IMAGE = 180224;   /* 接收器 APP 分区上限 176KiB */
  var CHUNK = 48;           /* 10 + COMMAND(2) + offset(4) + 48 = 64B */
  var MODE_APP = 0;
  var MODE_IAP = F.BOOT_MODE;

  function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
  function report64(reports) {
    return !!reports && reports.some(function (r) {
      return r.reportId === 0 && r.items && r.items.reduce(function (n, item) {
        return n + item.reportSize * item.reportCount;
      }, 0) === REPORT_LEN * 8;
    });
  }

  function HidOta(opts) {
    opts = opts || {};
    this.log = opts.log || function () {};
    this.onProgress = opts.onProgress || function () {};
    this.onDisconnect = opts.onDisconnect || function () {};
    this.device = null;
    this.identity = null;
    this.pending = null;
    this.seq = 0;
    this.parser = new F.Parser();
    this.chunkMax = CHUNK;
    this.maxImage = MAX_IMAGE;
    this.abortRequested = false;
    this._onReport = null;
    this._onDisconnect = null;
  }

  HidOta.isSupported = function () {
    return typeof navigator !== 'undefined' && 'hid' in navigator;
  };
  HidOta.prototype._isOtaIface = function (dev) {
    return !!dev && !!dev.collections && dev.collections.some(function (c) {
      return c.usagePage === USAGE_PAGE && c.usage === 1 &&
        report64(c.inputReports) && report64(c.outputReports);
    });
  };
  HidOta.prototype._sameDevice = function (dev) {
    return !!this.identity && dev.vendorId === this.identity.vid && dev.productId === this.identity.pid;
  };
  HidOta.prototype._rejectPending = function (err) {
    var p = this.pending;
    this.pending = null;
    if (p) { clearTimeout(p.timer); p.reject(err); }
  };
  HidOta.prototype._attach = function (dev) {
    var self = this;
    this._detach();
    this.device = dev;
    this._onReport = function (e) { self._handleReport(e); };
    this._onDisconnect = function (e) {
      if (!e || e.device !== dev) { return; }
      self._rejectPending(new OtaError('HID 设备已断开，升级未确认成功'));
      self._detach();
      self.log('WARN', 'HID 设备已断开');
      self.onDisconnect();
    };
    dev.addEventListener('inputreport', this._onReport);
    navigator.hid.addEventListener('disconnect', this._onDisconnect);
  };
  HidOta.prototype._detach = function () {
    if (this.device && this._onReport) { this.device.removeEventListener('inputreport', this._onReport); }
    if (typeof navigator !== 'undefined' && navigator.hid && this._onDisconnect) {
      navigator.hid.removeEventListener('disconnect', this._onDisconnect);
    }
    this.device = null;
    this._onReport = null;
    this._onDisconnect = null;
  };
  HidOta.prototype.requestDevice = async function () {
    if (!HidOta.isSupported()) { throw new OtaError('当前浏览器不支持 WebHID'); }
    var devices = await navigator.hid.requestDevice({ filters: [{ usagePage: USAGE_PAGE, usage: 1 }] });
    if (!devices || !devices.length) { throw new OtaError('未选择设备'); }
    if (!this._isOtaIface(devices[0])) { throw new OtaError('不是 FF01/usage 1、64B IN/OUT 的 BOOT 接口'); }
    return devices[0];
  };
  HidOta.prototype.open = async function (dev, expectedMode) {
    if (!this._isOtaIface(dev)) { throw new OtaError('设备不是 FR2012A BOOT HID 接口'); }
    if (this.identity && !this._sameDevice(dev)) { throw new OtaError('拒绝连接不同 VID/PID 的设备'); }
    if (!dev.opened) { await dev.open(); }
    this.parser = new F.Parser();
    this.seq = 0;
    this._attach(dev);
    try {
      var info = await this.getInfo(1000, 1);
      if (expectedMode !== undefined && expectedMode !== null && info.mode !== expectedMode) {
        throw new OtaError('设备模式与期望不符');
      }
      this.identity = { vid: dev.vendorId, pid: dev.productId };
      return info;
    } catch (e) {
      await this.close();
      throw e;
    }
  };
  HidOta.prototype.isConnected = function () { return !!this.device && this.device.opened; };
  HidOta.prototype.close = async function () {
    var dev = this.device;
    this._rejectPending(new OtaError('HID 连接已关闭'));
    this._detach();
    if (dev && dev.opened) { await dev.close(); }
  };

  HidOta.prototype._send = async function (cmd, params, seq) {
    if (!this.isConnected()) { throw new OtaError('HID 设备未连接'); }
    var body = F.buildCommand(cmd, params || new Uint8Array(0));
    var raw = F.encode(F.TYPE.COMMAND, seq, body);
    if (raw.length > REPORT_LEN) { throw new OtaError('BOOT 命令帧超过 64B 报告'); }
    var report = new Uint8Array(REPORT_LEN);
    report.set(raw);
    await this.device.sendReport(0, report);
  };

  HidOta.prototype._handleFrame = function (fr) {
    var p = this.pending;
    if (!p) { return; }
    if (fr.type === F.TYPE.ACK && fr.payload.length === 3) {
      if (fr.payload[0] !== F.TYPE.COMMAND || fr.payload[1] !== p.seq) { return; }
      if (fr.payload[2] !== 0) {
        this._rejectPending(new OtaError('BOOT 返回错误：' + F.errCodeName(fr.payload[2]), fr.payload[2]));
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
    if (fr.type === F.TYPE.STATUS && fr.payload.length === 8 && p.wantStatus) {
      if (fr.seq !== p.seq || !p.gotAck) { return; }
      clearTimeout(p.timer);
      this.pending = null;
      p.resolve(fr);
    }
  };

  HidOta.prototype._handleReport = function (e) {
    if (e.reportId !== 0) { return; }
    var b = new Uint8Array(e.data.buffer, e.data.byteOffset, e.data.byteLength);
    if (b.length !== REPORT_LEN) {
      this._rejectPending(new OtaError('BOOT 回复报告长度错误（期望64B）'));
      return;
    }
    if (b[0] === 0xAA && b[1] === 0x55) {
      this._rejectPending(new OtaError('检测到旧AA55帧；请先更新BOOT为v3帧协议'));
      return;
    }
    var frames = this.parser.feed(b);
    for (var i = 0; i < frames.length; i++) { this._handleFrame(frames[i]); }
  };

  HidOta.prototype._nextSeq = function () {
    this.seq = (this.seq + 1) & 0xFF;
    return this.seq;
  };

  /** 发送 v3 COMMAND 并等待匹配 ACK；wantStatus 时还需等待同 seq 的 STATUS。 */
  HidOta.prototype.request = async function (cmd, params, timeoutMs, retries, wantStatus) {
    if (this.pending) { throw new OtaError('已有 HID 请求等待应答'); }
    timeoutMs = timeoutMs || 1200;
    retries = retries === undefined ? 1 : retries;
    var seq = this._nextSeq();
    var lastErr = null;
    for (var attempt = 0; attempt <= retries; attempt++) {
      var self = this;
      var reply = new Promise(function (resolve, reject) {
        var p = { seq: seq, wantStatus: !!wantStatus, gotAck: false, resolve: resolve, reject: reject };
        p.timer = setTimeout(function () {
          if (self.pending === p) {
            self._rejectPending(new OtaTimeout('等待 CMD=0x' + cmd.toString(16) + (wantStatus ? ' STATUS' : ' ACK') + ' 超时'));
          }
        }, timeoutMs);
        self.pending = p;
      });
      reply.catch(function () {});
      try {
        try { await this._send(cmd, params, seq); } catch (e) { this._rejectPending(e); throw e; }
        return await reply;
      } catch (e) {
        lastErr = e;
        if (!(e instanceof OtaTimeout) || attempt === retries || !this.isConnected()) { throw e; }
        this.log('WARN', 'BOOT 应答超时，重试同一帧 seq=' + seq);
      }
    }
    throw lastErr || new OtaTimeout('请求失败');
  };

  HidOta.prototype.getInfo = async function (timeoutMs, retries) {
    var fr = await this.request(F.CMD.GET_STATUS, null, timeoutMs || 1000, retries === undefined ? 1 : retries, true);
    var info = F.parseBootStatus(fr.payload);
    if (info.role !== F.ROLE_DONGLE) {
      throw new OtaError('当前连接不是接收器 BOOT（role=' + info.role + '）');
    }
    if (info.versionCode < F.MIN_VERSION_CODE) {
      throw new OtaError('BOOT v' + info.version + ' 仅支持CRC16；请先用ROM烧录v0.3.0及以上BOOT');
    }
    if (!info.chunkMax || info.chunkMax % 4 || info.chunkMax > CHUNK) {
      throw new OtaError('BOOT 返回分片长度非法：' + info.chunkMax);
    }
    info.vid = this.device.vendorId;
    info.pid = this.device.productId;
    info.maxImage = MAX_IMAGE;
    this.chunkMax = info.chunkMax;
    this.maxImage = info.maxImage;
    return info;
  };
  HidOta.prototype.enterOta = async function () {
    await this.request(F.CMD.ENTER_BOOT, null, 1500, 0, false);
  };
  HidOta.prototype.fwBegin = async function (totalLen, crc) {
    if (!Number.isInteger(totalLen) || totalLen <= 0 || totalLen > this.maxImage || totalLen % 4) {
      throw new OtaError('镜像长度必须4字节对齐且不超过' + this.maxImage + 'B');
    }
    var a = new Uint8Array(8);
    var view = new DataView(a.buffer);
    view.setUint32(0, totalLen, true); view.setUint32(4, crc >>> 0, true);
    await this.request(F.CMD.FW_BEGIN, a, 3000, 1, false);
    return this.chunkMax;
  };
  HidOta.prototype.fwData = async function (offset, data) {
    if (!Number.isInteger(offset) || offset < 0 || offset % 4 || !data.length || data.length > this.chunkMax ||
        data.length % 4 || offset + data.length > this.maxImage) { throw new OtaError('FW_DATA 偏移/长度错误'); }
    var a = new Uint8Array(4 + data.length);
    new DataView(a.buffer).setUint32(0, offset, true);
    a.set(data, 4);
    await this.request(F.CMD.FW_DATA, a, 1500, 4, false);
  };
  HidOta.prototype.fwEnd = async function () {
    await this.request(F.CMD.FW_END, null, 3000, 0, false);
  };
  HidOta.prototype.fwAbort = async function () {
    try { await this.request(F.CMD.FW_ABORT, null, 1000, 0, false); } catch (e) { /* ignore */ }
  };
  HidOta.prototype.waitForMode = async function (expectedMode, timeoutMs) {
    if (!this.identity) { throw new OtaError('未绑定原设备，禁止自动重连'); }
    if (expectedMode !== MODE_IAP) { throw new OtaError('APP 不支持 BOOT OTA 查询，请手动验证新固件'); }
    var deadline = Date.now() + (timeoutMs || 20000);
    await this.close();
    while (Date.now() < deadline) {
      var list = (await navigator.hid.getDevices()).filter(function (dev) {
        return this._sameDevice(dev) && this._isOtaIface(dev);
      }, this);
      if (list.length > 1) { throw new OtaError('存在多个相同 VID/PID 的设备，请仅保留目标接收器后手动选择'); }
      if (list.length === 1) {
        try { return { device: list[0], info: await this.open(list[0], expectedMode) }; }
        catch (e) { this.log('WARN', '原设备 BOOT 校验失败：' + e.message); }
      }
      await sleep(200);
    }
    throw new OtaTimeout('等待原设备进入 BOOT 模式超时');
  };
  HidOta.prepare = function (raw) {
    var total = Math.ceil(raw.length / 4) * 4;
    if (!raw.length || total > MAX_IMAGE) { throw new OtaError('镜像必须非空且不超过176KiB（180224B）'); }
    var data = new Uint8Array(total);
    data.fill(0xFF); data.set(raw);
    return { raw: raw, data: data, rawLen: raw.length, total: total, crc: F.crc32(data) };
  };
  HidOta.prototype.flash = async function (raw, opts) {
    opts = opts || {};
    var prepared = HidOta.prepare(raw);
    this.abortRequested = false;
    var info = await this.getInfo(1000, 1);
    if (prepared.total > info.maxImage) {
      throw new OtaError('接收器镜像 ' + prepared.total + 'B 超过上限 ' + info.maxImage + 'B');
    }
    this.log('INFO', 'BOOT 版本 ' + info.version + '，分片 ' + this.chunkMax + 'B');
    await this.fwBegin(prepared.total, prepared.crc);
    var chunk = this.chunkMax;
    for (var off = 0; off < prepared.total; off += chunk) {
      if (this.abortRequested) { await this.fwAbort(); throw new OtaError('用户已中止升级'); }
      await this.fwData(off, prepared.data.subarray(off, Math.min(off + chunk, prepared.total)));
      this.onProgress(Math.min(off + chunk, prepared.total), prepared.total);
    }
    await this.fwEnd();
    this.log('OK', 'FW_END 已确认，BOOT 将搬运并复位；新 APP 运行情况需手动验证');
    return prepared;
  };
  HidOta.prototype.abort = function () { this.abortRequested = true; };
  function modeName(mode) { return mode === MODE_IAP ? 'BOOT/OTA' : 'APP'; }
  var api = { HidOta: HidOta, USAGE_PAGE: USAGE_PAGE, REPORT_LEN: REPORT_LEN,
    CHUNK: CHUNK, MAX_IMAGE: MAX_IMAGE, MODE_APP: MODE_APP, MODE_IAP: MODE_IAP, modeName: modeName };
  global.OtaHid = api;
  if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
