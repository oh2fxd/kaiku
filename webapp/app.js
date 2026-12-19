/* Arctic Tracker - lightweight web UI.
 * Plain DOM, no framework, no build step. Talks to the REST API in
 * components/networking/api_rest.c through net.js.
 */
'use strict';

const $ = id => document.getElementById(id);
const esc = s => String(s === undefined || s === null ? '' : s)
  .replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

let tab = 'status';
let viewGeneration = 0;

/* ------------------------------------------------------------------ */
/* role: the same firmware serves as iGate or tracker                  */
/* The role only arrives with /api/digi (behind auth), so the last     */
/* known value is cached and applied before the first request.         */
/* ------------------------------------------------------------------ */

const AT_ROLE = 'at_role';
const OTA_MANIFEST_URL = 'https://raw.githubusercontent.com/oh2fxd/kaiku/master/fw/current.json';
const OTA_BOARD = 'lilygo-t-twr-plus-2.1';

/* The profile is a switch in the header: exactly one of Tracker and iGate is
 * on, the other button and its tab are greyed out. Clicking one selects that
 * profile on the device and then opens its settings tab. */
let role = 'Tracker';

function applyRole(next) {
  role = next === 'iGate' ? 'iGate' : 'Tracker';
  document.title = 'Kaiku ' + role;
  const b = document.querySelector('header .brand');
  if (b) b.textContent = 'Kaiku ' + role;
  document.querySelectorAll('#roles button').forEach(btn => {
    const active = btn.dataset.role === role;
    btn.classList.toggle('on', active);
    btn.setAttribute('aria-pressed', active ? 'true' : 'false');
  });
  /* Only the active profile's settings tab exists; the other one is not
   * reachable from the web UI at all. The only way to change profile is the
   * switch in the header or the menu on the handheld. */
  document.querySelectorAll('#nav button').forEach(btn => {
    const own = btn.dataset.tab === 'aprs' ? 'Tracker'
      : btn.dataset.tab === 'igate' ? 'iGate' : null;
    if (own) btn.hidden = own !== role;
  });
  localStorage.setItem(AT_ROLE, role);
}

applyRole(localStorage.getItem(AT_ROLE) || 'Tracker');

/* The line under the title follows the active profile's identity. */
async function refreshDev() {
  try {
    const [a, info] = await Promise.all([AT.get('/api/aprs'), AT.get('/api/info')]);
    $('dev').textContent = a.mycall + ' \u00b7 ' + info.version;
  } catch (e) {
    /* cosmetic only; the status view sets the same line */
  }
}

async function syncRole() {
  try {
    const d = await AT.get('/api/digi');
    const next = d.igateOn ? 'iGate' : 'Tracker';
    if (next === role) return;
    /* Changed from the handheld menu: follow it here too. */
    applyRole(next);
    await refreshDev();
    if (tab === 'aprs' || tab === 'igate')
      await select(next === 'iGate' ? 'igate' : 'aprs');
  } catch (e) {
    /* keep the cached role; a failure here is a request/auth error only */
  }
}

/* PUT /api/digi rewrites every field in the object, so the current settings
 * are read back and only the profile bit is changed. */
let switching = false;

async function setRole(next) {
  if (switching) return;
  if (next === role) {
    await select(next === 'iGate' ? 'igate' : 'aprs');
    return;
  }
  const buttons = document.querySelectorAll('#roles button');
  switching = true;
  buttons.forEach(b => { b.disabled = true; });
  try {
    const d = await AT.get('/api/digi');
    d.igateOn = next === 'iGate' ? 1 : 0;
    await AT.put('/api/digi', d);
    applyRole(next);
    await refreshDev();
    toast(next + ' profile on');
    await select(next === 'iGate' ? 'igate' : 'aprs');
  } catch (e) {
    fail(e);
    await syncRole();
  } finally {
    switching = false;
    buttons.forEach(b => { b.disabled = false; });
  }
}

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

let toastTimer = null;
function toast(text, bad) {
  const box = $('msg');
  box.textContent = text;
  box.className = bad ? 'show err' : 'show';
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { box.className = ''; }, 2600);
}

function fail(e) {
  toast((e && e.message) || 'Request failed', true);
}

function versionParts(value) {
  const match = /^v?(\d+)\.(\d+)(?:\.(\d+))?$/.exec(String(value || ''));
  return match ? [Number(match[1]), Number(match[2]), Number(match[3] || 0)] : null;
}

function compareVersions(a, b) {
  const left = versionParts(a), right = versionParts(b);
  if (!left || !right) return null;
  for (let i = 0; i < left.length; i++)
    if (left[i] !== right[i]) return left[i] > right[i] ? 1 : -1;
  return 0;
}

function boardId(value) {
  return String(value || '').toLowerCase().replace(/[^a-z0-9]/g, '');
}

async function checkForUpdate(info, misc, current = () => true) {
  const status = $('ota-status'), check = $('check-update'), install = $('install-update');
  if (!status || !check || !install) return;
  check.disabled = true;
  install.hidden = true;
  status.textContent = 'Checking the latest GitHub release…';
  let timer;
  try {
    const controller = new AbortController();
    timer = setTimeout(() => controller.abort(), 10000);
    const response = await fetch(OTA_MANIFEST_URL, {
      cache: 'no-store', signal: controller.signal
    });
    if (!response.ok) throw new Error('GitHub returned HTTP ' + response.status);
    const release = await response.json();
    if (!current()) return;
    const comparison = compareVersions(release.version, info.version);
    if (!comparison) throw new Error('GitHub manifest or device version is invalid');
    if (boardId(release.board) !== boardId(OTA_BOARD) ||
        boardId(info.device) !== boardId(OTA_BOARD)) {
      status.textContent = 'The published OTA image targets ' + release.board +
        '; this device is ' + info.device + '.';
      return;
    }
    if (misc.fwurl || misc.fwwurl) {
      status.textContent = 'Custom firmware URLs are configured on this device. Reset both URLs before using the GitHub update.';
      return;
    }
    if (comparison === 0) {
      status.textContent = 'Kaiku ' + info.version + ' is current.';
      return;
    }
    if (comparison < 0) {
      status.textContent = 'This device is running ' + info.version +
        ', newer than the published release ' + release.version + '.';
      return;
    }
    status.textContent = 'Kaiku ' + release.version + ' is available (installed: ' + info.version + ').';
    install.textContent = 'Install ' + release.version;
    install.hidden = false;
    install.onclick = () => installUpdate(release.version, current);
  } catch (e) {
    if (current()) status.textContent = 'Could not check GitHub: ' + ((e && e.message) || 'request failed');
  } finally {
    if (timer !== undefined) clearTimeout(timer);
    if (current()) check.disabled = false;
  }
}

async function installUpdate(version, current) {
  const status = $('ota-status'), check = $('check-update'), install = $('install-update');
  if (!status || !check || !install || !window.confirm(
    'Install Kaiku ' + version + ' from GitHub now? The tracker will reboot.')) return;
  check.disabled = true;
  install.disabled = true;
  status.textContent = 'Installing Kaiku ' + version + ' and its matching web UI. Keep the tracker powered on.';
  let rebooting = false;
  try {
    const result = await AT.put('/api/fwupgrade', {}, 180000);
    if (/already current/i.test(String(result))) {
      status.textContent = 'The tracker already has the latest firmware.';
      install.hidden = true;
    } else if (/upgrade success/i.test(String(result))) {
      rebooting = true;
      status.textContent = 'Kaiku ' + version + ' installed. The tracker is rebooting; reload this page in about a minute.';
    } else {
      status.textContent = String(result || 'The update request completed.');
    }
  } catch (e) {
    status.textContent = e && e.auth
      ? 'Sign in again with the device API key, then retry the update.'
      : 'The update could not be confirmed: ' + ((e && e.message) || 'request failed') +
        '. If the tracker is rebooting, wait a minute and reload this page.';
  } finally {
    if (current() && !rebooting) {
      check.disabled = false;
      install.disabled = false;
    }
  }
}

/* ------------------------------------------------------------------ */
/* generic form                                                        */
/* ------------------------------------------------------------------ */

function fieldHTML(f, data) {
  const val = data[f.id];
  if (f.type === 'bool') {
    return '<label class="chk"><input type="checkbox" id="' + f.id + '"' +
      (val ? ' checked' : '') + '><span>' + esc(f.label) + '</span></label>';
  }
  if (f.type === 'sel' || f.type === 'boolsel') {
    /* boolsel arrives as JSON true/false from cJSON_AddBoolToObject, but its
     * options are '0'/'1'; without this the select always showed "Tracker". */
    const cur = f.type === 'boolsel' ? (val ? '1' : '0') : String(val);
    const opts = (f.opts || []).map(o =>
      '<option value="' + esc(o[0]) + '"' + (cur === String(o[0]) ? ' selected' : '') + '>' + esc(o[1]) + '</option>').join('');
    return '<label class="f"><span>' + esc(f.label) + '</span><select id="' + f.id + '">' + opts + '</select></label>';
  }
  let type = 'text', step = '', v = val === undefined || val === null ? '' : val;
  if (f.type === 'num') { type = 'number'; step = ' step="1"'; }
  if (f.type === 'coord') { type = 'number'; step = ' step="0.00001"'; }
  if (f.type === 'mhz') { type = 'number'; step = ' step="0.0125"'; v = (Number(val) || 0) / 10000; v = v ? v.toFixed(4).replace(/0+$/, '') : ''; }
  if (f.type === 'pass') { type = 'password'; }
  const hint = f.hint ? '<em>' + esc(f.hint) + '</em>' : '';
  return '<label class="f"><span>' + esc(f.label) + '</span><input id="' + f.id + '" type="' + type + '"' +
    step + (f.min !== undefined ? ' min="' + f.min + '"' : '') +
    (f.max !== undefined ? ' max="' + f.max + '"' : '') +
    (type === 'number' ? ' required' : '') + ' value="' + esc(v) + '"' +
    (f.extra ? ' ' + f.extra : '') + '>' + hint + '</label>';
}

function formHTML(desc, data) {
  return '<form class="grid" onsubmit="return false">' + desc.map(f => fieldHTML(f, data)).join('') + '</form>';
}

function formRead(desc, base) {
  const out = Object.assign({}, base);
  for (const f of desc) {
    const el = $(f.id);
    if (!el) continue;
    if (f.type === 'bool') out[f.id] = el.checked ? 1 : 0;
    else if (f.type === 'num') out[f.id] = parseInt(el.value, 10) || 0;
    else if (f.type === 'coord') out[f.id] = parseFloat(el.value) || 0;
    else if (f.type === 'boolsel') out[f.id] = el.value === '1' ? 1 : 0;
    else if (f.type === 'mhz') out[f.id] = Math.round((parseFloat(el.value) || 0) * 10000);
    else out[f.id] = el.value;
  }
  return out;
}

function saveBar(label) {
  return '<div class="row"><button id="save" class="primary">' + (label || 'Save') + '</button></div>';
}

async function withSave(desc, data, path, view, after) {
  if (!view) return;
  $('save').onclick = async () => {
    const btn = $('save');
    btn.disabled = true;
    try {
      const forms = Array.from($('view').querySelectorAll('form'));
      if (!forms.every(formEl => formEl.reportValidity())) return;
      const form = formRead(desc, data);
      await AT.put(path, form);
      if (after) after(form);
      toast('Saved');
    } catch (e) {
      fail(e);
    } finally {
      btn.disabled = false;
    }
  };
}

/* ------------------------------------------------------------------ */
/* views                                                               */
/* ------------------------------------------------------------------ */

async function viewStatus(v, current = () => true) {
  const [info, aprs, misc] = await Promise.all([
    AT.get('/api/info'), AT.get('/api/aprs'), AT.get('/api/misc')
  ]);
  if (!current()) return;
  const pct = Number(info.vpercent);
  const batt = [
    info.vbatt + ' V',
    (pct >= 0 && pct <= 100 ? pct + '%' : ''),
    info.charging ? 'charging' : ''
  ].filter(Boolean).join(' \u00b7 ');

  $('dev').textContent = aprs.mycall + ' \u00b7 ' + info.version;

  const rows = [
    ['Device', info.device],
    ['Firmware', info.version],
    ['Serial', info.serialno],
    ['Battery', batt + ' (' + info.battstatus + ')'],
    ['WiFi', info.ap + ' (' + info.ipaddr + ')'],
    ['SoftAP', info.softap ? 'enabled' : 'off'],
    ['Heap', Math.round(info.heap / 1024) + ' kB free'],
    ['Flash', Math.round(info.flash / 1048576) + ' MB'],
    ['Filesystem', Math.round(info.freefs / 1024) + ' / ' + Math.round(info.sizefs / 1024) + ' kB free'],
    ['MAC', info.macaddr]
  ].map(r => '<tr><th>' + esc(r[0]) + '</th><td>' + esc(r[1]) + '</td></tr>').join('');

  v.innerHTML = '<div class="card"><table class="kv">' + rows + '</table></div>' +
    '<h2>Software updates</h2>' +
    '<div id="ota-status" class="card" role="status" aria-live="polite" aria-atomic="true">Checking the latest GitHub release…</div>' +
    '<div class="row"><button id="check-update" type="button">Check for updates</button>' +
    '<button id="install-update" type="button" class="primary" hidden>Install update</button>' +
    '<button id="refresh" type="button">Refresh</button></div>' +
    '<p class="hint">The update installs the matching firmware and web UI, then reboots the tracker. Keep it powered on.</p>';
  $('refresh').onclick = () => select('status');
  $('check-update').onclick = () => checkForUpdate(info, misc, current);
  $('install-update').hidden = true;
  checkForUpdate(info, misc, current);
}

/* ------------------------------------------------------------------ */
/* RX history                                                          */
/* ------------------------------------------------------------------ */

let rxTimer = null;

function stopRxRefresh() {
  if (rxTimer) { clearInterval(rxTimer); rxTimer = null; }
}

function clock(t) {
  if (!t) return '--';
  const date = new Date(t * 1000);
  return Number.isFinite(date.getTime()) ? date.toLocaleString() : '--';
}

function distance(r) {
  if (r.dist === undefined || r.dist === null || !Number.isFinite(Number(r.dist)))
    return '&#8212;';
  const meters = Number(r.dist);
  return meters < 1000 ? meters + ' m' : (meters / 1000).toFixed(1) + ' km';
}

async function rxRows() {
  const data = await AT.get('/api/rx');
  const rows = (data && data.stations) || [];
  if (!rows.length)
    return '<p class="hint">Nothing heard yet. Stations appear here as their packets arrive.</p>';
  return '<table class="rx"><thead><tr><th>Date / time</th><th>Station</th><th>Distance</th><th>RSSI</th><th>Packets</th></tr></thead><tbody>' +
    rows.map(r =>
      '<tr><td class="nw">' + esc(clock(r.t)) + '</td>' +
      '<td class="nw">' + esc(r.call) + '</td>' +
      '<td class="nw">' + distance(r) + '</td>' +
      '<td class="nw">' + esc(r.rssi) + '</td>' +
      '<td class="nw">' + esc(r.count) + '</td></tr>'
    ).join('') + '</tbody></table>';
}

async function viewRx(v, current = () => true) {
  const rows = await rxRows();
  if (!current()) return;
  v.innerHTML = '<h2>Heard stations</h2>' +
    '<p class="hint">Last 50 stations, newest first. A station is updated in place when it is heard again. Dates and times are shown in your local timezone.</p>' +
    '<div id="rxbox" class="card rx-scroll">' + rows + '</div>';
  stopRxRefresh();
  let refreshing = false;
  rxTimer = setInterval(async () => {
    if (!current() || refreshing) return;
    const box = $('rxbox');
    if (!box || tab !== 'rx') { stopRxRefresh(); return; }
    refreshing = true;
    try {
      const html = await rxRows();
      if (current()) box.innerHTML = html;
    } catch (e) {
      if (current()) { stopRxRefresh(); fail(e); }
    } finally { refreshing = false; }
  }, 5000);
}

/* APRS symbol table 1 (/) entries worth offering. The value is the two
 * characters the firmware stores in SYMBOL: table and code. */
const SYMBOLS = [
  ['/>', 'Car'], ['/v', 'Van'], ['/k', 'Truck'], ['/j', 'Jeep'],
  ['/b', 'Bicycle'], ['/[', 'Human / portable'], ['/-', 'House / QTH'],
  ['/a', 'Ambulance'], ['/U', 'Bus'], ['/s', 'Ship'], ['/Y', 'Yacht'],
  ['/^', 'Aircraft'], ['/O', 'Balloon'], ['/_', 'Weather station'],
  ['/#', 'Digipeater'], ['/&', 'iGate'], ['/I', 'TCP/IP'], ['/n', 'Node'],
  ['/l', 'Laptop'], ['/r', 'Repeater'], ['/T', 'Thunderstorm']
];

function symbolFields(current) {
  const known = SYMBOLS.some(o => o[0] === current);
  const opts = SYMBOLS.slice();
  if (!known && current) opts.unshift([current, 'Current (' + current + ')']);
  return APRS_FIELDS.map(f => f.id === 'symbol'
    ? Object.assign({}, f, { type: 'sel', opts: opts })
    : f);
}

const POS_FIELDS = [
  { id: 'poslat', label: 'Latitude', type: 'coord', min: -90, max: 90 },
  { id: 'poslon', label: 'Longitude', type: 'coord', min: -180, max: 180 }
];

const APRS_FIELDS = [
  { id: 'mycall', label: 'Callsign', extra: 'maxlength="9" autocapitalize="characters"' },
  { id: 'symbol', label: 'Station symbol', type: 'sel', opts: SYMBOLS },
  { id: 'path', label: 'Path', extra: 'maxlength="60" autocapitalize="characters"' },
  { id: 'comment', label: 'Status comment', extra: 'maxlength="39"' },
  { id: 'txfreq', label: 'TX frequency (MHz)', type: 'mhz', min: 144, max: 146 },
  { id: 'txlow', label: 'Low TX power (0.5 W; off = 2 W)', type: 'bool' },
  { id: 'maxpause', label: 'Max pause (s)', type: 'num', min: 0, max: 3600 },
  { id: 'minpause', label: 'Min pause (s)', type: 'num', min: 0, max: 250 },
  { id: 'mindist', label: 'Min distance (m)', type: 'num', min: 0, max: 250 },
  { id: 'compress', label: 'Compressed position', type: 'bool' }
];

/* A small Leaflet map. Clicking it writes the coordinates into the two
 * inputs above, so the form still saves them like any other field. If the
 * CDN cannot be reached (device offline) the inputs keep working. */
const LEAFLET_CSS = 'https://unpkg.com/leaflet@1.9.4/dist/leaflet.css';
const LEAFLET_JS = 'https://unpkg.com/leaflet@1.9.4/dist/leaflet.js';
let leafletWait = null;

/* Load Leaflet only when the map is actually shown: the page paints without
 * waiting for a CDN, and a device with no internet loses nothing. */
function loadLeaflet(done) {
  if (window.L) return done(null);
  if (leafletWait) { leafletWait.push(done); return; }
  leafletWait = [done];
  const link = document.createElement('link');
  link.rel = 'stylesheet';
  link.href = LEAFLET_CSS;
  document.head.appendChild(link);
  const sc = document.createElement('script');
  sc.src = LEAFLET_JS;
  const finish = err => {
    const wait = leafletWait || [];
    leafletWait = null;
    wait.forEach(f => f(err));
  };
  sc.onload = () => finish(null);
  sc.onerror = () => finish(new Error('cdn'));
  document.head.appendChild(sc);
}

function mountMap(lat, lon) {
  const el = $('map');
  if (!el) return;
  if (!window.L) {
    el.innerHTML = '<p class="hint">Loading map&hellip;</p>';
    loadLeaflet(err => {
      if (document.getElementById('map') !== el) return;
      if (err) $('map').innerHTML = '<p class="hint">Map needs internet access. Enter the coordinates below.</p>';
      else mountMap(lat, lon);
    });
    return;
  }
  const has = lat !== 0 || lon !== 0;
  const map = L.map(el).setView(has ? [lat, lon] : [69.9, 27.0], has ? 12 : 4);
  L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png', {
    maxZoom: 18, attribution: '&copy; OpenStreetMap'
  }).addTo(map);

  const setInputs = p => {
    $('poslat').value = p.lat.toFixed(5);
    $('poslon').value = p.lng.toFixed(5);
  };
  const place = (p, marker) => {
    if (marker) marker.setLatLng(p);
    else {
      marker = L.marker(p, { draggable: true }).addTo(map);
      marker.on('dragend', () => setInputs(marker.getLatLng()));
    }
    return marker;
  };

  let mk = has ? place(L.latLng(lat, lon), null) : null;
  map.on('click', e => { mk = place(e.latlng, mk); setInputs(e.latlng); });
  setTimeout(() => map.invalidateSize(), 0);
}

async function viewAprs(v, current = () => true) {
  const d = await AT.get('/api/aprs');
  if (!current()) return;
  const fields = symbolFields(d.symbol);
  v.innerHTML = '<h2>Station</h2>' +
    '<p class="hint">Callsign, symbol and beaconing for the tracker profile.</p>' +
    formHTML(fields, d) + saveBar();
  await withSave(fields, d, '/api/aprs', true);
}

const IGATE_FIELDS = [
  { id: 'igtrackOn', label: 'Gate own reports', type: 'bool' },
  { id: 'server', label: 'Server', extra: 'autocapitalize="none"' },
  { id: 'port', label: 'Port', type: 'num', min: 1, max: 65535 },
  { id: 'user', label: 'APRS-IS user', extra: 'autocapitalize="characters"' },
  { id: 'passcode', label: 'Passcode', type: 'num', min: 0, max: 65535 },
  { id: 'filter', label: 'Filter', extra: 'autocapitalize="none"' },
  { id: 'igateBeacon', label: 'Own position to APRS-IS (min, 0 = off)', type: 'num', min: 0, max: 1440 }
];

/* APRS-IS passcode: the standard hash of the base callsign (no SSID),
 * 0x73e2 XOR each character shifted by 8 for even positions, masked to 15 bit.
 * e.g. N0CALL -> 13023. */
function aprsPasscode(call) {
  const base = String(call || '').toUpperCase().split('-')[0].trim();
  if (!base) return 0;
  let h = 0x73e2;
  for (let i = 0; i < base.length; i++)
    h ^= base.charCodeAt(i) << (i % 2 === 0 ? 8 : 0);
  return h & 0x7fff;
}

/* The iGate reports its static position to APRS-IS (IGATE.BEACON) and has no
 * GNSS, so the map lives here. The tracker takes its position from GNSS.
 * The callsign and symbol are the iGate's own: the firmware keeps a separate
 * pair per profile, so switching roles never changes the other one. */
async function viewIgate(v, current = () => true) {
  const [d, a] = await Promise.all([AT.get('/api/digi'), AT.get('/api/aprs')]);
  if (!current()) return;
  applyRole(d.igateOn ? 'iGate' : 'Tracker');
  const idFields = [
    { id: 'mycall', label: 'Callsign', extra: 'autocapitalize="characters"' },
    symbolFields(a.symbol).find(f => f.id === 'symbol')
  ];
  const cur = Object.assign({}, d, { mycall: a.mycall, symbol: a.symbol });
  v.innerHTML = '<h2>iGate</h2>' +
    '<p class="hint">This callsign and symbol are used by the iGate profile only.</p>' +
    formHTML(idFields, cur) + formHTML(IGATE_FIELDS, d) +
    '<p class="hint">Passcode is computed from the APRS-IS user callsign (SSID ignored) when you edit that field.</p>' +
    '<h2>Static position</h2>' +
    '<p class="hint">Beaconed to APRS-IS on this position (no RF). Click the map or type the coordinates.</p>' +
    '<div id="map"></div>' +
    formHTML(POS_FIELDS, a) +
    saveBar();
  mountMap(Number(a.poslat) || 0, Number(a.poslon) || 0);
  const user = $('user'), pass = $('passcode');
  if (user && pass) {
    const calc = () => {
      if (user.value.trim())
        pass.value = aprsPasscode(user.value);
    };
    user.addEventListener('input', calc);
    if (!Number(pass.value))
      calc();
  }
  $('save').onclick = async () => {
    const btn = $('save');
    btn.disabled = true;
    try {
      const forms = Array.from($('view').querySelectorAll('form'));
      if (!forms.every(formEl => formEl.reportValidity())) return;
      /* PUT /api/digi rewrites every field it is given, so start from the
       * values just read and override only the ones on the form. */
      const form = formRead(IGATE_FIELDS, cur);
      const id = formRead(idFields, cur);
      const pos = formRead(POS_FIELDS, a);
      await AT.put('/api/digi', Object.assign({}, d, form));
      const identity = id.mycall !== a.mycall || id.symbol !== a.symbol;
      const moved = pos.poslat !== (Number(a.poslat) || 0) ||
                    pos.poslon !== (Number(a.poslon) || 0);
      if (identity || moved) {
        try {
          await AT.put('/api/aprs',
            Object.assign({}, a, pos, { mycall: id.mycall, symbol: id.symbol }));
        } catch (e) {
          toast('iGate settings saved; station identity or position was not saved: ' +
            ((e && e.message) || 'request failed'), true);
          return;
        }
      }
      toast('Saved');
      if (identity) {
        a.mycall = id.mycall;
        a.symbol = id.symbol;
        await refreshDev();
      }
      if (moved) {
        a.poslat = pos.poslat;
        a.poslon = pos.poslon;
      }
    } catch (e) {
      fail(e);
    } finally {
      btn.disabled = false;
    }
  };
}

async function viewWifi(v, current = () => true) {
  const d = await AT.get('/api/wifi');
  if (!current()) return;
  const fields = [
    { id: 'apssid', label: 'This device SoftAP', extra: 'readonly' },
    { id: 'appass', label: 'New SoftAP password', type: 'pass' }
  ];
  /* Show the configured networks and the next empty slot; the later slots
   * are left out of the form and keep their stored values on save. */
  let last = -1;
  for (let i = 0; i < 6; i++)
    if (d['ap_' + i + '_ssid']) last = i;
  const upto = Math.min(last + 1, 5);
  for (let i = 0; i <= upto; i++) {
    if (d['ap_' + i + '_ssid'] === undefined) continue;
    fields.push({ id: 'ap_' + i + '_ssid', label: 'Network ' + (i + 1), extra: 'autocapitalize="none"' });
    fields.push({ id: 'ap_' + i + '_pw', label: 'Network ' + (i + 1) + ' password', type: 'pass' });
  }
  v.innerHTML = '<h2>WiFi</h2>' + formHTML(fields, d) +
    '<p class="hint">Networks are tried in order. Leave passwords blank to keep them for existing networks.</p>' + saveBar();
  await withSave(fields, d, '/api/wifi', true, () => select('wifi'));
}

/* ------------------------------------------------------------------ */
/* boot                                                                */
/* ------------------------------------------------------------------ */

async function select(name) {
  const generation = ++viewGeneration;
  const current = () => generation === viewGeneration;
  tab = name;
  stopRxRefresh();
  document.querySelectorAll('#nav button').forEach(b => b.classList.toggle('on', b.dataset.tab === name));
  document.querySelectorAll('#nav button').forEach(b => {
    if (b.dataset.tab === name) b.setAttribute('aria-current', 'page');
    else b.removeAttribute('aria-current');
  });
  const v = $('view');
  v.innerHTML = '<p class="hint">Loading\u2026</p>';
  try {
    if (name === 'status') await viewStatus(v, current);
    else if (name === 'rx') await viewRx(v, current);
    else if (name === 'aprs') await viewAprs(v, current);
    else if (name === 'igate') await viewIgate(v, current);
    else await viewWifi(v, current);
  } catch (e) {
    if (!current()) return;
    if (e && e.auth) { v.innerHTML = ''; fail(e); return; }
    v.innerHTML = '<p class="err">' + esc(e.message) + '</p>';
  }
}

document.querySelectorAll('#nav button').forEach(b => {
  b.onclick = () => {
    const t = b.dataset.tab;
    /* Reaching for a profile's tab means using that profile. */
    if (t === 'aprs' && role !== 'Tracker') return setRole('Tracker');
    if (t === 'igate' && role !== 'iGate') return setRole('iGate');
    select(t);
  };
});

document.querySelectorAll('#roles button').forEach(b => {
  b.onclick = () => setRole(b.dataset.role);
});

const login = $('login');
login.addEventListener('cancel', event => event.preventDefault());
$('login-form').onsubmit = async event => {
  event.preventDefault();
  const button = event.submitter;
  button.disabled = true;
  $('login-error').textContent = '';
  AT.key = $('login-key').value;
  $('login-key').value = '';
  try {
    await AT.get('/api/info');
    login.close();
    await syncRole();
    await select(tab);
  } catch (e) {
    AT.key = '';
    $('login-error').textContent = e.auth ? 'The API key was rejected.' : e.message;
    $('login-key').focus();
  } finally {
    button.disabled = false;
  }
};

login.showModal();
/* Follow profile changes made on the handheld while signed in. */
setInterval(() => { if (!switching && AT.key && !login.open) syncRole(); }, 15000);
