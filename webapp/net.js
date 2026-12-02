/* Arctic Tracker - minimal REST client.
 *
 * No frameworks, no build step. Implements the same HMAC scheme as
 * components/networking/security.c:
 *
 *   key   = PBKDF2-HMAC-SHA256(API.KEY, SALT_APIKEY, 16384, 32 bytes)
 *   msg   = nonce(12 base64 chars) + [base64(sha256(body))]
 *   sig   = base64(HMAC-SHA256(key, msg))
 *   hdr   = Authorization: Arctic-Hmac tracker;<nonce>;<sig>
 *
 * WebCrypto is only available in a secure context, but the tracker only
 * serves HTTPS, so that is always the case here.
 */
'use strict';

const AT_SALT = "Qcb_N56Z9e@A1.8),&#++ekwR]?xc<y_";
const AT_ITER = 16384;
const AT_STORE = 'arctic.apikey';
const AT_TXT = new TextEncoder();

function at_b64(buf) {
  let s = '';
  const b = new Uint8Array(buf);
  for (let i = 0; i < b.length; i++) s += String.fromCharCode(b[i]);
  return btoa(s);
}

async function at_derive(pass) {
  const base = await crypto.subtle.importKey(
    'raw', AT_TXT.encode(pass), 'PBKDF2', false, ['deriveBits']);
  const bits = await crypto.subtle.deriveBits(
    { name: 'PBKDF2', salt: AT_TXT.encode(AT_SALT), iterations: AT_ITER, hash: 'SHA-256' },
    base, 256);
  return crypto.subtle.importKey('raw', bits, { name: 'HMAC', hash: 'SHA-256' }, false, ['sign']);
}

const AT = {
  key: null,

  saved() { return localStorage.getItem(AT_STORE) || ''; },

  async unlock(pass) {
    this.key = await at_derive(pass);
    localStorage.setItem(AT_STORE, pass);
  },

  lock() {
    this.key = null;
    localStorage.removeItem(AT_STORE);
  },

  async request(path, method, body) {
    if (!this.key) throw new Error('locked');
    const payload = body === undefined ? null : JSON.stringify(body);
    const nonce = at_b64(crypto.getRandomValues(new Uint8Array(8))).slice(0, 12);
    let msg = nonce;
    if (payload !== null) {
      msg += at_b64(await crypto.subtle.digest('SHA-256', AT_TXT.encode(payload)));
    }
    const sig = at_b64(await crypto.subtle.sign('HMAC', this.key, AT_TXT.encode(msg)));
    const headers = { Authorization: 'Arctic-Hmac tracker;' + nonce + ';' + sig };
    if (payload !== null) headers['Content-Type'] = 'application/json';

    const res = await fetch(path, {
      method: method || 'GET',
      headers: headers,
      body: payload === null ? undefined : payload,
      cache: 'no-store'
    });
    const text = await res.text();
    if (res.status === 401) {
      const err = new Error('API key rejected');
      err.auth = true;
      throw err;
    }
    if (!res.ok) throw new Error(text.trim().slice(0, 120) || ('HTTP ' + res.status));
    try { return JSON.parse(text); } catch (e) { return text; }
  },

  get(path) { return this.request(path, 'GET'); },
  put(path, body) { return this.request(path, 'PUT', body); }
};
