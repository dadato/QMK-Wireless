/* 与 sk32sim/scenarios.py 对齐：默认仅查询，不改Flash/绑定、不发送按键。 */
(function (global) {
  'use strict';
  var F = global.DbgFrame || require('./frame.js');
  function Checks(onResult) { this.passed = 0; this.failed = 0; this.onResult = onResult || function () {}; }
  Checks.prototype.check = function (ok, name, detail) { if (ok) { this.passed++; } else { this.failed++; } this.onResult({ ok: !!ok, name: name, detail: detail || '' }); return !!ok; };
  Checks.prototype.note = function (name, detail) { this.onResult({ ok: null, name: name, detail: detail || '' }); };
  Checks.prototype.eq = function (got, exp, name) { return this.check(got === exp, name, 'got=' + got + ' exp=' + exp); };
  async function smoke(c, link, ch) {
    var s = await c.getStatus();
    ch.check(F.MODE_NAMES[s.mode] !== undefined, '模式', s.modeName);
    ch.check(s.channel >= 0 && s.channel < 3, 'BLE槽', String(s.channel));
    ch.check(s.battery === 0xFF || (s.battery >= 0 && s.battery <= 100), '电量', s.batteryText);
    var bv = await c.getBatteryVoltage();
    ch.check(bv.source === 0 || bv.source === 1, '电池来源', bv.sourceName);
    ch.check(bv.periodMs >= 20 && bv.periodMs <= 60000 && bv.dividerRatio >= 10 && bv.dividerRatio <= 640,
      '采样参数', bv.periodMs + 'ms / ' + bv.dividerText);
    var rf = await c.getRfTestStatus();
    ch.check(rf.state === 0 || rf.state === 1, '射频测试状态', rf.active ? 'active' : 'idle');
    if (rf.active) {
      ch.check(rf.mode === 1 && rf.channel < 40 && rf.frequencyMhz >= 2400 && rf.frequencyMhz <= 2500 &&
        rf.powerDbm >= -10 && rf.powerDbm <= 10 && rf.remainingMs <= 60000, '射频参数',
      'ch=' + rf.channel + ' ' + rf.frequencyMhz + 'MHz ' + rf.powerDbm + 'dBm');
    }
    ch.note('覆盖范围', '仅UART只读状态/电压/射频测试状态查询，不证明BLE、2.4G、VIA或USB实机通过');
  }
  var LIST = [{ id: 'smoke', label: 'smoke · v3 状态/电压/射频状态只读查询', hint: '仅UART只读，不改变绑定/Flash或发送按键', destructive: false, run: smoke }];
  var MAP = { smoke: LIST[0] };
  async function runScenario(id, c, link, opts) {
    opts = opts || {}; var spec = MAP[id]; if (!spec) { throw new F.BridgeError('v3 不支持场景：' + id); }
    var results = [], timeouts = 0, before = link.statsSnapshot();
    var ch = new Checks(function (r) { results.push(r); if (opts.onResult) { opts.onResult(r, spec); } });
    try { await spec.run(c, link, ch); } catch (e) {
      if (e.name === 'BridgeTimeout') { timeouts++; }
      ch.check(false, e.name === 'BridgeTimeout' ? '超时' : '失败', e.message);
    }
    return { id: id, label: spec.label, passed: ch.passed, failed: ch.failed, timeouts: timeouts,
      retries: link.statsSnapshot().retries - before.retries, results: results };
  }
  async function runAll(c, link, opts) {
    opts = opts || {}; if (opts.onScenario) { opts.onScenario('smoke', 'start'); }
    var r = await runScenario('smoke', c, link, opts); if (opts.onScenario) { opts.onScenario('smoke', 'done', r); } return [r];
  }
  var api = { Checks: Checks, LIST: LIST, MAP: MAP, runScenario: runScenario, runAll: runAll };
  global.DbgScenarios = api; if (typeof module === 'object' && module.exports) { module.exports = api; }
})(typeof window !== 'undefined' ? window : globalThis);
