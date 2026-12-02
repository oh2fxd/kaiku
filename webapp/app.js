/* Arctic Tracker - lightweight web UI.
 * Plain DOM, no framework, no build step. Talks to the REST API in
 * components/networking/api_rest.c through net.js.
 */
'use strict';

const $ = id => document.getElementById(id);
const esc = s => String(s === undefined || s === null ? '' : s)
  .replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

let tab = 'status';

/* ------------------------------------------------------------------ */
/* role: the same firmware serves as iGate or tracker                  */
/* The role only arrives with /api/digi (behind auth), so the last     */
/* known value is cached and applied before the first request.         */
/* ------------------------------------------------------------------ */

const AT_ROLE = 'at_role';

function showRole(role) {
  document.title = 'Kaiku ' + role;
  const b = document.querySelector('header .brand');
  if (b) b.textContent = 'Kaiku ' + role;
  localStorage.setItem(AT_ROLE, role);
}

showRole(localStorage.getItem(AT_ROLE) || 'Tracker');

async function syncRole() {
  try {
    const d = await AT.get('/api/digi');
    showRole(d.igateOn ? 'iGate' : 'Tracker');
  } catch (e) {
    /* keep the cached role; a failure here is a request/auth error only */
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

function needKey() {
  $('key').value = '';
  const d = $('unlock');
  if (!d.open) d.showModal();
}

function fail(e) {
  if (e && e.auth) {
    AT.lock();
    $('lockbtn').hidden = true;
    $('dev').textContent = '';
    $('view').innerHTML = '';
    needKey();
  } else {
    toast((e && e.message) || 'Request failed', true);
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
  if (f.type === 'sel') {
    const opts = (f.opts || []).map(o =>
      '<option value="' + esc(o[0]) + '"' + (String(val) === String(o[0]) ? ' selected' : '') + '>' + esc(o[1]) + '</option>').join('');
    return '<label class="f"><span>' + esc(f.label) + '</span><select id="' + f.id + '">' + opts + '</select></label>';
  }
  let type = 'text', step = '', v = val === undefined || val === null ? '' : val;
  if (f.type === 'num') { type = 'number'; step = ' step="1"'; }
  if (f.type === 'coord') { type = 'number'; step = ' step="0.00001"'; }
  if (f.type === 'mhz') { type = 'number'; step = ' step="0.0125"'; v = (Number(val) || 0) / 10000; v = v ? v.toFixed(4).replace(/0+$/, '') : ''; }
  if (f.type === 'pass') { type = 'password'; }
  const hint = f.hint ? '<em>' + esc(f.hint) + '</em>' : '';
  return '<label class="f"><span>' + esc(f.label) + '</span><input id="' + f.id + '" type="' + type + '"' +
    step + ' value="' + esc(v) + '"' + (f.extra ? ' ' + f.extra : '') + '>' + hint + '</label>';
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

/* mDNS discovery in /api/trackers can take a while; never let it hold up the
 * status page. */
function withTimeout(p, ms) {
  return Promise.race([p, new Promise((_, rej) => setTimeout(() => rej(new Error('timeout')), ms))]);
}

async function viewStatus(v) {
  const [info, aprs] = await Promise.all([
    AT.get('/api/info'), AT.get('/api/aprs')
  ]);
  const pct = Number(info.vpercent);
  const batt = [
    info.vbatt + ' V',
    (pct >= 0 && pct <= 100 ? pct + '%' : ''),
    info.charging ? 'charging' : ''
  ].filter(Boolean).join(' &middot; ');

  $('dev').textContent = aprs.mycall + ' \u00b7 ' + info.version;

  const rows = [
    ['Device', info.device],
    ['Firmware', info.version],
    ['Serial', info.serialno],
    ['Battery', batt + ' <span class="hint">' + esc(info.battstatus) + '</span>'],
    ['WiFi', info.ap + ' (' + info.ipaddr + ')'],
    ['mDNS', 'https://' + String(info.mdns || '').replace(/\.local$/, '') + '.local/'],
    ['SoftAP', info.softap ? 'enabled' : 'off'],
    ['Heap', Math.round(info.heap / 1024) + ' kB free'],
    ['Flash', Math.round(info.flash / 1048576) + ' MB'],
    ['Filesystem', Math.round(info.freefs / 1024) + ' / ' + Math.round(info.sizefs / 1024) + ' kB free'],
    ['MAC', info.macaddr]
  ].map(r => '<tr><th>' + esc(r[0]) + '</th><td>' + r[1] + '</td></tr>').join('');

  v.innerHTML = '<div class="card"><table class="kv">' + rows + '</table></div>' +
    '<h3>Trackers on this network</h3>' +
    '<div id="trk"><p class="hint">Looking for devices&hellip;</p></div>' +
    '<div class="row"><button id="refresh">Refresh</button></div>';
  $('refresh').onclick = () => select('status');

  try {
    const trackers = await withTimeout(AT.get('/api/trackers'), 5000);
    const others = (trackers || []).filter(t => t && t.host).map(t =>
      '<li><a href="https://' + esc(t.host) + ':' + esc(t.port) + '/">' + esc(t.name) + '</a> ' +
      '<span class="hint">' + esc(t.host) + ':' + esc(t.port) + '</span></li>').join('');
    const box = $('trk');
    if (box) box.innerHTML = others ? '<ul class="list">' + others + '</ul>' : '<p class="hint">None found (mDNS).</p>';
  } catch (e) {
    const box = $('trk');
    if (box) box.innerHTML = '<p class="hint">Discovery timed out - other devices are not listed.</p>';
  }
}

/* ------------------------------------------------------------------ */
/* RX history                                                          */
/* ------------------------------------------------------------------ */

let rxTimer = null;

function stopRxRefresh() {
  if (rxTimer) { clearInterval(rxTimer); rxTimer = null; }
}

/* Split a TNC2 frame: SRC>DST[,DIGI*]:payload */
function splitFrame(f) {
  const i = f.indexOf(':');
  const hdr = i < 0 ? f : f.slice(0, i);
  const info = i < 0 ? '' : f.slice(i + 1);
  const gt = hdr.indexOf('>');
  const src = gt < 0 ? hdr : hdr.slice(0, gt);
  const rest = gt < 0 ? '' : hdr.slice(gt + 1);
  const comma = rest.indexOf(',');
  return {
    src,
    dst: comma < 0 ? rest : rest.slice(0, comma),
    path: comma < 0 ? '' : rest.slice(comma + 1),
    info
  };
}

function clock(t) {
  if (!t) return '--:--:--';
  return new Date(t * 1000).toTimeString().slice(0, 8);
}

async function rxRows() {
  const rows = await AT.get('/api/rx');
  if (!rows || !rows.length)
    return '<p class="hint">Nothing received yet. Frames show up here as they arrive.</p>';
  return '<table class="rx"><thead><tr><th>Time</th><th>Station</th><th>Frame</th><th>RSSI</th></tr></thead><tbody>' +
    rows.map(r => {
      const c = splitFrame(r.frame || '');
      return '<tr><td class="nw">' + esc(clock(r.t)) + '</td>' +
        '<td class="nw">' + esc(c.src) + ' &#8250; ' + esc(c.dst) +
        (c.path ? '<br><em>via ' + esc(c.path) + '</em>' : '') + '</td>' +
        '<td class="info">' + esc(c.info) + '</td>' +
        '<td class="nw">' + esc(r.rssi) + '</td></tr>';
    }).join('') + '</tbody></table>';
}

async function viewRx(v) {
  v.innerHTML = '<h2>Received packets</h2>' +
    '<p class="hint">Last 16 frames, newest first.</p>' +
    '<div id="rxbox" class="card">' + await rxRows() + '</div>';
  stopRxRefresh();
  rxTimer = setInterval(async () => {
    const box = $('rxbox');
    if (!box || tab !== 'rx') { stopRxRefresh(); return; }
    try { box.innerHTML = await rxRows(); }
    catch (e) { stopRxRefresh(); fail(e); }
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
  { id: 'poslat', label: 'Latitude', type: 'coord' },
  { id: 'poslon', label: 'Longitude', type: 'coord' }
];

const APRS_FIELDS = [
  { id: 'mycall', label: 'Callsign', extra: 'maxlength="9" autocapitalize="characters"' },
  { id: 'symbol', label: 'Station symbol', type: 'sel', opts: SYMBOLS },
  { id: 'path', label: 'Path', extra: 'maxlength="60" autocapitalize="characters"' },
  { id: 'comment', label: 'Status comment', extra: 'maxlength="60"' },
  { id: 'txfreq', label: 'TX frequency (MHz)', type: 'mhz' },
  { id: 'txlow', label: 'Low TX power (0.5 W; off = 2 W)', type: 'bool' },
  { id: 'maxpause', label: 'Max pause (s)', type: 'num' },
  { id: 'minpause', label: 'Min pause (s)', type: 'num' },
  { id: 'mindist', label: 'Min distance (m)', type: 'num' },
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
      if (!document.getElementById('map')) return;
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

async function viewAprs(v) {
  const d = await AT.get('/api/aprs');
  const fields = symbolFields(d.symbol);
  v.innerHTML = '<h2>Station</h2>' + formHTML(fields, d) + saveBar();
  await withSave(fields, d, '/api/aprs', true);
}

const IGATE_FIELDS = [
  { id: 'igateOn', label: 'iGate on', type: 'bool' },
  { id: 'igtrackOn', label: 'Gate own reports', type: 'bool' },
  { id: 'server', label: 'Server', extra: 'autocapitalize="none"' },
  { id: 'port', label: 'Port', type: 'num' },
  { id: 'user', label: 'APRS-IS user', extra: 'autocapitalize="characters"' },
  { id: 'passcode', label: 'Passcode', type: 'num' },
  { id: 'filter', label: 'Filter', extra: 'autocapitalize="none"' },
  { id: 'igateBeacon', label: 'Own position to APRS-IS (min, 0 = off)', type: 'num' }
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
 * GNSS, so the map lives here. The tracker takes its position from GNSS. */
async function viewIgate(v) {
  const [d, a] = await Promise.all([AT.get('/api/digi'), AT.get('/api/aprs')]);
  showRole(d.igateOn ? 'iGate' : 'Tracker');
  v.innerHTML = '<h2>iGate</h2>' + formHTML(IGATE_FIELDS, d) +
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
      const form = formRead(IGATE_FIELDS, d);
      await AT.put('/api/digi', form);
      const pos = formRead(POS_FIELDS, a);
      const moved = pos.poslat !== (Number(a.poslat) || 0) ||
                    pos.poslon !== (Number(a.poslon) || 0);
      if (moved)
        await AT.put('/api/aprs', Object.assign({}, a, pos));
      showRole(form.igateOn ? 'iGate' : 'Tracker');
      toast('Saved');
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

async function viewWifi(v) {
  const d = await AT.get('/api/wifi');
  const fields = [
    { id: 'apssid', label: 'This device SoftAP', extra: 'readonly' },
    { id: 'appass', label: 'SoftAP password', extra: 'autocapitalize="none"' }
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
  /* API key and the track-log server key are deliberately not editable here:
   * both are credentials, and a mistyped key locks the UI out of the device.
   * They are set from the serial shell (apikey, tracklog). */
  v.innerHTML = '<h2>WiFi</h2>' + formHTML(fields, d) +
    '<p class="hint">Networks are tried in order. The API key and track-log key are set from the serial shell only.</p>' + saveBar();
  await withSave(fields, d, '/api/wifi', true);
}

/* ------------------------------------------------------------------ */
/* boot                                                                */
/* ------------------------------------------------------------------ */

async function select(name) {
  tab = name;
  stopRxRefresh();
  document.querySelectorAll('#nav button').forEach(b => b.classList.toggle('on', b.dataset.tab === name));
  const v = $('view');
  if (!AT.key) { v.innerHTML = ''; needKey(); return; }
  v.innerHTML = '<p class="hint">Loading\u2026</p>';
  try {
    if (name === 'status') await viewStatus(v);
    else if (name === 'rx') await viewRx(v);
    else if (name === 'aprs') await viewAprs(v);
    else if (name === 'igate') await viewIgate(v);
    else await viewWifi(v);
  } catch (e) {
    if (e && e.auth) { v.innerHTML = ''; fail(e); return; }
    v.innerHTML = '<p class="err">' + esc(e.message) + '</p>';
  }
}

document.querySelectorAll('#nav button').forEach(b => { b.onclick = () => select(b.dataset.tab); });

$('lockbtn').onclick = () => {
  AT.lock();
  $('lockbtn').hidden = true;
  $('dev').textContent = '';
  $('view').innerHTML = '';
  needKey();
};

$('unlockform').addEventListener('submit', async ev => {
  const btn = ev.submitter;
  if (btn && btn.value === 'cancel') return;
  ev.preventDefault();
  const k = $('key').value.trim();
  if (!k) return;
  try {
    await AT.unlock(k);
    await AT.get('/api/info');
    await syncRole();
    $('unlock').close();
    $('lockbtn').hidden = false;
    await select(tab);
  } catch (e) {
    AT.key = null;
    localStorage.removeItem(AT_STORE);
    toast('Key rejected', true);
  }
});

(async function boot() {
  const saved = AT.saved();
  if (saved) {
    try {
      await AT.unlock(saved);
      await AT.get('/api/info');
      await syncRole();
      $('lockbtn').hidden = false;
      await select('status');
      return;
    } catch (e) {
      AT.key = null;
      localStorage.removeItem(AT_STORE);
    }
  }
  needKey();
})();
