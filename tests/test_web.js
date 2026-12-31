'use strict';
const assert = require('node:assert').strict;
const fs = require('node:fs');
const vm = require('node:vm');

async function main() {
  const elements = new Map();
  const element = id => {
    if (!elements.has(id)) elements.set(id, {
      innerHTML: '', textContent: '', classList: { toggle() {} },
      addEventListener() {}, showModal() { this.open = true; }, open: false
    });
    return elements.get(id);
  };
  const malicious = '<img src=x onerror=alert(1)>';
  let get = async path => path === '/api/info'
    ? { ap: malicious, device: malicious, vbatt: malicious, battstatus: malicious }
    : { mycall: 'N0CALL', version: 'test' };
  let finishUpdate;
  const app = fs.readFileSync('webapp/app.js', 'utf8');
  // Keep the production functions; omit only event registration / initial login.
  const source = app.slice(0, app.indexOf("document.querySelectorAll('#nav button').forEach(b => {\n  b.onclick"));
  const context = {
    document: {
      getElementById: element, querySelectorAll: () => [], querySelector: () => null
    },
    localStorage: { getItem: () => null, setItem() {} },
    window: { confirm: () => true },
    setInterval() { return 1; }, clearInterval() {},
    setTimeout() { return 1; }, clearTimeout() {},
    AT: {
      get: path => get(path),
      put: (path, body, timeout) => {
        assert.equal(path, '/api/fwupgrade');
        assert.equal(timeout, 180000);
        return new Promise(resolve => { finishUpdate = resolve; });
      }
    },
  };
  vm.runInNewContext(source + '\nglobalThis.api = {viewStatus, select, distance, clock, viewRx, compareVersions, installUpdate};', context, { timeout: 1000 });
  assert.equal(context.api.compareVersions('v4.23', 'v4.23'), 0);
  assert.equal(context.api.compareVersions('v4.24', 'v4.23'), 1);
  assert.equal(context.api.compareVersions('invalid', 'v4.23'), null);
  const pendingUpdate = context.api.installUpdate('v4.25', () => true);
  assert(element('ota-status').innerHTML.includes('Please wait up to 3 minutes'));
  assert(element('ota-status').innerHTML.includes('Do not turn off or disconnect the device'));
  assert(element('ota-status').innerHTML.includes('ota-progress-bar'));
  finishUpdate('FW upgrade success');
  await pendingUpdate;
  await context.api.viewStatus(element('view'));
  assert(!element('view').innerHTML.includes('<img'));
  assert(element('view').innerHTML.includes('&lt;img'));
  assert.equal(context.api.distance({ dist: malicious }), '&#8212;');

  // Date and time must come from the same local instant, including near midnight.
  const dates = ['2026-12-07T22:30:45Z', '2026-12-08T22:30:45Z'].map(t => new Date(t));
  const stamps = dates.map(date => date.getTime() / 1000);
  for (const [i, stamp] of stamps.entries())
    assert.equal(context.api.clock(stamp), dates[i].toLocaleString());
  assert.notEqual(context.api.clock(stamps[0]), context.api.clock(stamps[1]));
  for (const stamp of [undefined, null, 0, 'invalid', Infinity])
    assert.equal(context.api.clock(stamp), '--');
  get = async () => ({ stations: stamps.map(t => ({
    t, call: 'N0CALL', dist: 100, rssi: -70, count: 1
  })) });
  await context.api.viewRx(element('view'));
  const heard = element('view').innerHTML;
  assert(heard.includes('<th>Date / time</th>'));
  assert(heard.includes('local timezone'));
  for (const date of dates) assert(heard.includes(date.toLocaleString()));

  let resolveInfo, resolveAprs, resolveMisc;
  get = path => new Promise(resolve => {
    if (path === '/api/info') resolveInfo = resolve;
    if (path === '/api/aprs') resolveAprs = resolve;
    if (path === '/api/misc') resolveMisc = resolve;
  });
  const stale = context.api.select('status');
  get = async () => ({ ap_0_ssid: 'safe' });
  await context.api.select('wifi');
  const newest = element('view').innerHTML;
  resolveInfo({ device: 'STALE RESPONSE' });
  resolveAprs({ mycall: 'N0CALL' });
  resolveMisc({});
  await stale;
  assert.equal(element('view').innerHTML, newest);
  assert(newest.includes('<h2>WiFi</h2>'));

  let options;
  const net = { AbortSignal: { timeout(ms) { assert.equal(ms, 20000); return 'bounded'; } },
    fetch: async (path, opt) => {
      options = opt;
      return { ok: true, text: async () => '{"ok":true}' };
    } };
  vm.runInNewContext(fs.readFileSync('webapp/net.js', 'utf8') + '\nglobalThis.api = AT;', net, { timeout: 1000 });
  await net.api.get('/api/info');
  assert.equal(options.signal, 'bounded');
  let timeoutCallback, cleared = 0, aborted = false, rejectRequest = false;
  const fallback = {
    AbortSignal: {},
    AbortController: class {
      constructor() { this.signal = 'fallback-signal'; }
      abort() { aborted = true; }
    },
    setTimeout(fn, ms) { assert.equal(ms, 20000); timeoutCallback = fn; return 42; },
    clearTimeout(id) { assert.equal(id, 42); cleared++; },
    fetch: async (path, opt) => {
      assert.equal(opt.signal, 'fallback-signal');
      if (rejectRequest) throw new Error('network failure');
      return { ok: true, text: async () => '{"ok":true}' };
    }
  };
  vm.runInNewContext(fs.readFileSync('webapp/net.js', 'utf8') + '\nglobalThis.api = AT;', fallback, { timeout: 1000 });
  await fallback.api.get('/api/info');
  assert.equal(cleared, 1);
  timeoutCallback();
  assert(aborted);
  rejectRequest = true;
  await assert.rejects(fallback.api.get('/api/info'), /network failure/);
  assert.equal(cleared, 2);
  console.log('PASS browser: Heard date/time, status escaping, distance injection, stale view, timeout and fallback cleanup');
}
main().catch(error => { console.error(error); process.exitCode = 1; });
