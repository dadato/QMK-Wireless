/* OTA 升级 Web 应用 —— 流程编排（UI / 固件解析 / 状态机 / 进度 / 日志）
 * 模组：SerialOta（WebSerial，v3指令口，ENTER_BOOT进入BOOT后升级）
 * 接收器：HidOta（WebHID，BOOT EP4 64B内承载v3 COMMAND/ACK/STATUS）
 */
(function () {
  'use strict';

  var F = window.OtaFrame;
  var MAX_IMAGE = 180224;

  /* ============================ DOM 工具 ============================ */

  function $(id) { return document.getElementById(id); }

  /* ============================ 日志 ============================ */

  var logBox = $('logBox');

  function ts() {
    var d = new Date();
    function p(n, w) { return String(n).padStart(w, '0'); }
    return p(d.getHours(), 2) + ':' + p(d.getMinutes(), 2) + ':' + p(d.getSeconds(), 2) +
      '.' + p(d.getMilliseconds(), 3);
  }

  function log(level, msg) {
    var line = document.createElement('div');
    var t = document.createElement('span'); t.className = 't'; t.textContent = ts();
    var l = document.createElement('span'); l.className = 'lvl ' + level; l.textContent = level;
    var m = document.createElement('span'); m.className = 'm'; m.textContent = msg;
    line.appendChild(t); line.appendChild(l); line.appendChild(m);
    logBox.appendChild(line);
    logBox.scrollTop = logBox.scrollHeight;
    while (logBox.childElementCount > 2000) { logBox.removeChild(logBox.firstChild); }
  }

  $('logClear').addEventListener('click', function () { logBox.innerHTML = ''; });
  $('logCopy').addEventListener('click', function () {
    var text = Array.prototype.map.call(logBox.children, function (el) {
      return el.children[0].textContent + ' ' + el.children[1].textContent + ' ' + el.children[2].textContent;
    }).join('\n');
    if (navigator.clipboard) {
      navigator.clipboard.writeText(text).then(function () { log('OK', '日志已复制到剪贴板'); },
        function (e) { log('ERR', '复制失败：' + e.message); });
    }
  });

  /* ============================ 兼容性检测 ============================ */

  var hasSerial = window.OtaSerial && window.OtaSerial.SerialOta.isSupported();
  var hasHid = window.OtaHid && window.OtaHid.HidOta.isSupported();

  (function initCompat() {
    var box = $('compat');
    function badge(text, cls) {
      var b = document.createElement('span');
      b.className = 'badge ' + (cls || '');
      b.textContent = text;
      box.appendChild(b);
    }
    badge('WebSerial ' + (hasSerial ? '可用' : '不可用'), hasSerial ? 'ok' : 'err');
    badge('WebHID ' + (hasHid ? '可用' : '不可用'), hasHid ? 'ok' : 'err');
    badge(window.isSecureContext ? '安全上下文' : '非安全上下文',
      window.isSecureContext ? 'ok' : 'warn');

    $('kbConnect').disabled = !hasSerial;
    $('kbBaudSel').disabled = !hasSerial;
    $('kbChunk').disabled = true; /* 分片由BOOT STATUS协商：模组56B/接收器48B */
    if (!hasSerial) { $('tabKb').classList.add('muted'); }
    if (!hasHid) { $('dgConnect').disabled = true; $('tabDg').classList.add('muted'); }
    if (!window.isSecureContext) {
      log('WARN', '当前不是安全上下文，WebHID/WebSerial 可能被拒绝；请用 localhost 或 file:// 打开');
    }
  })();

  /* ============================ Tab 切换 ============================ */

  var tabs = document.querySelectorAll('.tab');
  Array.prototype.forEach.call(tabs, function (tab) {
    tab.addEventListener('click', function () {
      Array.prototype.forEach.call(tabs, function (t) { t.classList.remove('active'); });
      tab.classList.add('active');
      $('panelKb').classList.add('hidden');
      $('panelDg').classList.add('hidden');
      $(tab.dataset.panel).classList.remove('hidden');
    });
  });

  /* ============================ 阶段指示 ============================ */

  var KB_STAGES = ['IDLE', 'PORT_OPEN', 'BEGIN', 'TRANSFERRING', 'END', 'DONE'];
  var DG_STAGES = ['IDLE', 'BOOT_OPEN', 'BEGIN', 'TRANSFERRING', 'END', 'DONE'];

  function buildStages(container, names) {
    container.innerHTML = '';
    names.forEach(function (n) {
      var s = document.createElement('span');
      s.className = 'stage';
      s.textContent = n;
      s.dataset.name = n;
      container.appendChild(s);
    });
  }
  buildStages($('kbStages'), KB_STAGES);
  buildStages($('dgStages'), DG_STAGES);

  /** state: 'active' | 'done' | 'fail' | null */
  function setStage(container, name, state) {
    var el = container.querySelector('[data-name="' + name + '"]');
    if (!el) { return; }
    el.classList.remove('active', 'done', 'fail');
    if (state) { el.classList.add(state); }
  }
  function resetStages(container) {
    Array.prototype.forEach.call(container.children, function (el) {
      el.classList.remove('active', 'done', 'fail');
    });
  }

  /* ============================ 进度 ============================ */

  function makeProgress(fillId, pctId, rateId, etaId) {
    var fill = $(fillId), pct = $(pctId), rate = $(rateId), eta = $(etaId);
    var t0 = 0, lastBytes = 0, lastT = 0;
    return {
      reset: function () {
        fill.style.width = '0%'; pct.textContent = '0%'; rate.textContent = ''; eta.textContent = '';
        t0 = 0; lastBytes = 0; lastT = 0;
      },
      update: function (done, total) {
        var now = performance.now();
        if (!t0) { t0 = now; lastT = now; lastBytes = 0; }
        var percent = total ? (done * 100 / total) : 0;
        fill.style.width = percent.toFixed(1) + '%';
        pct.textContent = percent.toFixed(1) + '%  (' + fmtBytes(done) + ' / ' + fmtBytes(total) + ')';

        var dt = (now - lastT) / 1000;
        if (dt >= 0.4) {
          var inst = (done - lastBytes) / dt;
          rate.textContent = fmtBytes(inst) + '/s';
          lastBytes = done; lastT = now;
          var avg = done / ((now - t0) / 1000);
          if (avg > 0 && done < total) {
            eta.textContent = '剩余约 ' + fmtTime((total - done) / avg);
          } else if (done >= total) {
            eta.textContent = '';
          }
        }
      },
      done: function () {
        fill.style.width = '100%'; pct.textContent = '100%';
      }
    };
  }

  function fmtBytes(n) {
    if (n < 1024) { return n.toFixed(0) + ' B'; }
    if (n < 1024 * 1024) { return (n / 1024).toFixed(1) + ' KB'; }
    return (n / 1024 / 1024).toFixed(2) + ' MB';
  }
  function fmtTime(s) {
    s = Math.max(1, Math.round(s));
    if (s < 60) { return s + ' 秒'; }
    return Math.floor(s / 60) + ' 分 ' + (s % 60) + ' 秒';
  }

  var kbProgress = makeProgress('kbFill', 'kbPct', 'kbRate', 'kbEta');
  var dgProgress = makeProgress('dgFill', 'dgPct', 'dgRate', 'dgEta');

  /* ============================ 固件加载 ============================ */

  var firmware = null;   /* { name, raw: Uint8Array, prepared: {...} } */

  function parseIntelHex(text) {
    var lines = text.split(/\r?\n/);
    var segs = [];
    var base = 0;
    for (var i = 0; i < lines.length; i++) {
      var line = lines[i].trim();
      if (!line || line.charAt(0) !== ':') { continue; }
      var hex = line.slice(1);
      if (!/^[0-9a-f]+$/i.test(hex) || hex.length % 2 || hex.length < 10) {
        throw new Error('HEX 记录格式错误（行 ' + (i + 1) + '）');
      }
      var bytes = [];
      for (var j = 0; j + 1 < hex.length; j += 2) { bytes.push(parseInt(hex.substr(j, 2), 16)); }
      var len = bytes[0];
      if (bytes.length !== len + 5 || bytes.reduce(function (sum, b) { return sum + b; }, 0) % 256) {
        throw new Error('HEX 长度或校验和错误（行 ' + (i + 1) + '）');
      }
      var addr = (bytes[1] << 8) | bytes[2];
      var type = bytes[3];
      var data = bytes.slice(4, 4 + len);
      if (type === 0x00) {
        segs.push({ addr: base + addr, data: data });
      } else if (type === 0x02) {
        base = ((data[0] << 8) | data[1]) << 4;
      } else if (type === 0x04) {
        base = ((data[0] << 8) | data[1]) << 16;
      } else if (type === 0x01) {
        break;
      }
    }
    if (!segs.length) { throw new Error('HEX 文件中未找到数据记录'); }
    var lo = Infinity, hi = 0;
    segs.forEach(function (s) {
      if (s.addr < lo) { lo = s.addr; }
      if (s.addr + s.data.length > hi) { hi = s.addr + s.data.length; }
    });
    if (lo !== 0x10020000 || hi - lo > MAX_IMAGE) {
      throw new Error('HEX 必须是 0x10020000 开始的 APP，不超过176KiB；不能使用 BOOT/整机镜像');
    }
    var out = new Uint8Array(hi - lo);
    out.fill(0xFF);
    segs.forEach(function (s) { out.set(s.data, s.addr - lo); });
    return out;
  }

  $('fwFile').addEventListener('change', function (ev) {
    var file = ev.target.files && ev.target.files[0];
    firmware = null;
    $('fwClear').disabled = !file;
    if (!file) {
      $('fwInfo').className = 'fw-info muted';
      $('fwInfo').textContent = '未选择文件';
      refreshStartButtons();
      return;
    }
    var reader = new FileReader();
    reader.onerror = function () {
      $('fwInfo').className = 'fw-info reject';
      $('fwInfo').textContent = '读取文件失败';
      refreshStartButtons();
    };
    reader.onload = function () {
      try {
        var raw = new Uint8Array(reader.result);
        if (/\.(hex|ihex)$/i.test(file.name)) {
          raw = parseIntelHex(new TextDecoder('utf-8').decode(raw));
          log('INFO', '已解析 Intel HEX → bin ' + raw.length + 'B');
        }
        if (raw.length > MAX_IMAGE) {
          throw new Error('镜像 ' + raw.length + 'B 超过176KiB（180224B）上限');
        }
        var prepared = window.OtaHid.HidOta.prepare(raw);
        firmware = { name: file.name, raw: raw, prepared: prepared };
        $('fwInfo').className = 'fw-info fine';
        $('fwInfo').textContent = file.name + '　原始 ' + prepared.rawLen + ' B → 补齐 ' + prepared.total +
          ' B　CRC32 0x' + prepared.crc.toString(16).toUpperCase().padStart(8, '0') +
          '　分片由 BOOT STATUS 协商（模组56B / 接收器48B）';
        log('OK', '已加载固件 ' + file.name + '（' + prepared.total + 'B，CRC32 0x' +
          prepared.crc.toString(16).toUpperCase().padStart(8, '0') + '）');
      } catch (e) {
        firmware = null;
        $('fwInfo').className = 'fw-info reject';
        $('fwInfo').textContent = '无法使用该文件：' + e.message;
        log('ERR', '固件加载失败：' + e.message);
      }
      refreshStartButtons();
    };
    reader.readAsArrayBuffer(file);
  });

  $('fwClear').addEventListener('click', function () {
    $('fwFile').value = '';
    firmware = null;
    $('fwClear').disabled = true;
    $('fwInfo').className = 'fw-info muted';
    $('fwInfo').textContent = '未选择文件';
    refreshStartButtons();
  });

  /* ============================ 通道 B：键盘模组（串口） ============================ */

  var kb = { ota: null, state: 'idle' };  /* idle | connected | busy */

  function refreshStartButtons() {
    $('kbStart').disabled = !(firmware && kb.state === 'connected');
    $('dgStart').disabled = !(firmware && dg.state === 'connected');
  }

  function kbSetState(s) {
    kb.state = s;
    $('kbConnect').disabled = (s === 'busy') || !hasSerial;
    $('kbConnect').textContent = (s === 'connected' || s === 'busy') ? '断开串口' : '选择串口';
    $('kbAbort').disabled = (s !== 'busy');
    $('kbBaudSel').disabled = (s !== 'idle') || !hasSerial;
    refreshStartButtons();
  }

  function kbDescribe(s) {
    if (!s) { return '未读取状态'; }
    if (s.boot) {
      return 'BOOT模式　' + s.roleName + '　v' + s.version + '　分片 ' + s.chunkMax + 'B';
    }
    return 'APP模式 mode=' + s.mode + '　channel=' + s.channel + '　电量=' + s.battery;
  }

  $('kbConnect').addEventListener('click', async function () {
    if (kb.state === 'connected' || kb.state === 'busy') {
      if (kb.ota) { try { await kb.ota.close(); } catch (e) { /* ignore */ } }
      kb.ota = null;
      $('kbDev').className = 'dev-info muted';
      $('kbDev').textContent = '未连接';
      resetStages($('kbStages'));
      setStage($('kbStages'), 'IDLE', 'active');
      kbSetState('idle');
      log('INFO', '模组串口已断开');
      return;
    }
    try {
      var baud = parseInt($('kbBaudSel').value, 10) || 921600;
      kb.ota = new window.OtaSerial.SerialOta({
        baud: baud, log: log, onProgress: kbProgress.update,
        onDisconnect: function () {
          if (kb.state !== 'busy') {
            $('kbDev').className = 'dev-info muted';
            $('kbDev').textContent = '串口已断开';
            kbSetState('idle');
          }
        }
      });
      await kb.ota.connect();
      setStage($('kbStages'), 'IDLE', 'done');
      setStage($('kbStages'), 'PORT_OPEN', 'active');
      $('kbDev').className = 'dev-info fine';
      $('kbDev').textContent = '串口已打开 @' + baud + ' 8N1；尚未读取设备状态';
      kbSetState('connected');
      log('OK', '模组串口已打开 @' + baud + '；升级时会自动检测 APP/BOOT 并进入 BOOT');
      try {
        var st = await kb.ota.getStatus(900, 1);
        $('kbDev').textContent = kbDescribe(st);
        log('INFO', '模组当前状态：' + kbDescribe(st));
      } catch (e) {
        log('WARN', '读取模组状态失败：' + e.message);
      }
    } catch (e) {
      if (kb.ota) { try { await kb.ota.close(); } catch (ce) { /* ignore */ } }
      kb.ota = null;
      kbSetState('idle');
      var canceled = e && e.name === 'NotFoundError';
      log(canceled ? 'WARN' : 'ERR', canceled ? '未选择串口' : ('串口打开失败：' + e.message));
    }
  });

  $('kbStart').addEventListener('click', async function () {
    if (!firmware || !kb.ota || kb.state !== 'connected') { return; }
    var ota = kb.ota;
    kbSetState('busy');
    kbProgress.reset();
    resetStages($('kbStages'));
    setStage($('kbStages'), 'IDLE', 'done');
    setStage($('kbStages'), 'PORT_OPEN', 'done');
    setStage($('kbStages'), 'BEGIN', 'active');
    log('INFO', '======== 开始模组 OTA ========');
    try {
      var r = await ota.flash(firmware.raw, {});
      kbProgress.done();
      setStage($('kbStages'), 'BEGIN', 'done');
      setStage($('kbStages'), 'TRANSFERRING', 'done');
      setStage($('kbStages'), 'END', 'done');
      setStage($('kbStages'), 'DONE', 'active');
      $('kbDev').textContent = kbDescribe(r.appStatus);
      log('OK', '======== 模组升级完成，新 APP 已应答 STATUS ========');
    } catch (e) {
      setStage($('kbStages'), 'DONE', 'fail');
      log('ERR', '模组升级失败：' + e.message);
    } finally {
      ota.abortRequested = false;
      kbSetState(ota.isConnected() ? 'connected' : 'idle');
    }
  });

  /* 传输中在 BEGIN/TRANSFERRING 之间切换阶段提示 */
  var kbStageTick = setInterval(function () {
    if (kb.state === 'busy') {
      var beg = $('kbStages').querySelector('[data-name="BEGIN"]');
      if (beg && beg.classList.contains('active')) {
        setStage($('kbStages'), 'BEGIN', 'done');
        setStage($('kbStages'), 'TRANSFERRING', 'active');
      }
    }
  }, 300);

  $('kbAbort').addEventListener('click', function () {
    if (kb.ota) { kb.ota.abort(); log('WARN', '已请求中止（将在当前分片后停下）'); }
  });

  /* ============================ 通道 A：接收器（HID） ============================ */

  var dg = { hid: null, state: 'idle', info: null };  /* idle | connected | busy */

  function dgSetState(s) {
    dg.state = s;
    $('dgConnect').disabled = (s === 'busy') || !hasHid;
    $('dgConnect').textContent = (s === 'connected' || s === 'busy') ? '断开设备' : '选择设备';
    $('dgAbort').disabled = (s !== 'busy');
    $('dgInfo').disabled = (s !== 'connected');
    refreshStartButtons();
  }

  function dgDescribe(info) {
    if (!info) { return '未通过 BOOT 信息校验'; }
    return window.OtaHid.modeName(info.mode) + ' 模式' +
      '　' + info.roleName + ' BOOT v' + info.version +
      '　分片 ' + info.chunkMax + 'B' +
      '　USB ' + hex16(info.vid) + ':' + hex16(info.pid);
  }

  function hex16(n) { return '0x' + (n & 0xFFFF).toString(16).toUpperCase().padStart(4, '0'); }

  $('dgConnect').addEventListener('click', async function () {
    if (dg.state === 'connected') {
      try { await dg.hid.close(); } catch (e) { /* ignore */ }
      dg.hid = null; dg.info = null;
      $('dgDev').className = 'dev-info muted';
      $('dgDev').textContent = '未连接';
      resetStages($('dgStages'));
      setStage($('dgStages'), 'IDLE', 'active');
      dgSetState('idle');
      log('INFO', 'HID 设备已断开');
      return;
    }
    try {
      dg.hid = new window.OtaHid.HidOta({
        log: log,
        onProgress: dgProgress.update,
        onDisconnect: function () {
          dg.info = null;
          $('dgDev').className = 'dev-info muted';
          $('dgDev').textContent = '设备已断开';
          if (dg.state !== 'busy') { dgSetState('idle'); }
        }
      });
      var dev = await dg.hid.requestDevice();
      log('INFO', '已选择设备：' + (dev.productName || '(未命名)'));
      dg.info = await dg.hid.open(dev);
      setStage($('dgStages'), 'IDLE', 'done');
      setStage($('dgStages'), 'BOOT_OPEN', 'active');
      $('dgDev').className = 'dev-info fine';
      $('dgDev').textContent = dgDescribe(dg.info);
      log('OK', '设备已连接：' + dgDescribe(dg.info));
      dgSetState('connected');
    } catch (e) {
      dg.hid = null; dg.info = null;
      dgSetState('idle');
      var canceled = e && (e.name === 'NotFoundError' || /未选择设备/.test(e.message || ''));
      log(canceled ? 'WARN' : 'ERR', canceled ? '未选择设备' : '连接失败：' + e.message);
    }
  });

  $('dgInfo').addEventListener('click', async function () {
    try {
      var info = await dg.hid.getInfo(1500, 1);
      dg.info = info;
      $('dgDev').textContent = dgDescribe(info);
      log('OK', '设备信息：' + dgDescribe(info));
    } catch (e) {
      log('ERR', '读取设备信息失败：' + e.message);
      try { await dg.hid.close(); } catch (closeError) { /* ignore */ }
      dg.info = null;
      $('dgDev').textContent = 'BOOT 信息校验失败，已断开';
      dgSetState('idle');
    }
  });

  $('dgStart').addEventListener('click', async function () {
    if (!firmware || !dg.hid) { return; }
    var hid = dg.hid;
    dgSetState('busy');
    dgProgress.reset();
    resetStages($('dgStages'));
    setStage($('dgStages'), 'IDLE', 'done');
    log('INFO', '======== 开始 Dongle OTA ========');
    try {
      dg.info = await hid.getInfo(1000, 0);
      $('dgDev').textContent = dgDescribe(dg.info);
      setStage($('dgStages'), 'BOOT_OPEN', 'done');
      log('INFO', '已确认接收器 BOOT 模式与 v3 STATUS；直接向 BOOT 传输');
      setStage($('dgStages'), 'BEGIN', 'active');
      setStage($('dgStages'), 'TRANSFERRING', 'active');
      await hid.flash(firmware.raw);
      dgProgress.done();
      setStage($('dgStages'), 'BEGIN', 'done');
      setStage($('dgStages'), 'TRANSFERRING', 'done');
      setStage($('dgStages'), 'END', 'done');

      setStage($('dgStages'), 'DONE', 'active');
      log('OK', '======== BOOT 已确认 FW_END，设备将搬运并复位 ========');
      log('INFO', '网页不支持查询 APP；请手动验证新固件运行情况');
      await hid.close();
    } catch (e) {
      setStage($('dgStages'), 'DONE', 'fail');
      log('ERR', '升级失败：' + e.message);
      log('WARN', '未收到 FW_END 成功 ACK 不能判定升级成功；必要时用 FR2012A ROM 工具重新烧录 BOOT/固件');
    } finally {
      hid.abortRequested = false;
      dgSetState(hid.isConnected() ? 'connected' : 'idle');
    }
  });

  var dgStageTick = setInterval(function () {
    if (dg.state === 'busy') {
      var beg = $('dgStages').querySelector('[data-name="BEGIN"]');
      if (beg && beg.classList.contains('active')) {
        setStage($('dgStages'), 'BEGIN', 'done');
        setStage($('dgStages'), 'TRANSFERRING', 'active');
      }
    }
  }, 300);

  $('dgAbort').addEventListener('click', function () {
    if (dg.hid) { dg.hid.abort(); log('WARN', '已请求中止（将在当前分片后停下）'); }
  });

  /* ============================ 启动 ============================ */

  setStage($('kbStages'), 'IDLE', 'active');
  setStage($('dgStages'), 'IDLE', 'active');
  log('INFO', 'BOOT 升级工具就绪：模组走串口自动进入BOOT并升级；接收器需先进入BOOT再选择其HID接口。');
  if (!hasSerial && !hasHid) {
    log('ERR', '当前浏览器不支持 WebSerial / WebHID，请使用 Chrome 或 Edge');
  }

  /* 调试出口：控制台可 OtaDebug.SerialOta.prepare(...) 等做离线核对 */
  window.OtaDebug = {
    SerialOta: window.OtaSerial.SerialOta,
    HidOta: window.OtaHid.HidOta,
    crc32: window.OtaFrame.crc32,
    frame: F
  };

  void kbStageTick; void dgStageTick;
})();
