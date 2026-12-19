/* Kaiku REST client. The API key lives in memory for the current page. */
'use strict';

const AT = {
  key: '',
  async request(method, path, body, timeoutMs = 20000) {
    let timer;
    let signal;
    if (typeof AbortSignal !== 'undefined' && typeof AbortSignal.timeout === 'function') {
      signal = AbortSignal.timeout(timeoutMs);
    } else {
      const controller = new AbortController();
      signal = controller.signal;
      timer = setTimeout(() => controller.abort(), timeoutMs);
    }
    try {
      const opt = {
        method,
        cache: 'no-store',
        headers: { Authorization: 'Bearer ' + this.key },
        signal
      };
      if (!this.key) delete opt.headers.Authorization;
      if (body !== undefined) {
        opt.headers['Content-Type'] = 'application/json';
        opt.body = JSON.stringify(body);
      }
      const r = await fetch(path, opt);
      const text = await r.text();
      let data = null;
      if (text) {
        try { data = JSON.parse(text); } catch (e) { data = text; }
      }
      if (!r.ok) {
        const msg = (data && data.error) || (typeof data === 'string' && data) || ('HTTP ' + r.status);
        const err = new Error(msg);
        err.status = r.status;
        if (r.status === 401) {
          this.key = '';
          err.auth = true;
          const login = document.getElementById('login');
          if (!login.open) login.showModal();
        }
        throw err;
      }
      return data;
    } finally {
      if (timer !== undefined) clearTimeout(timer);
    }
  },
  get(path) { return this.request('GET', path); },
  put(path, body, timeoutMs) { return this.request('PUT', path, body, timeoutMs); }
};
