/* Kaiku REST client.
 *
 * The firmware's REST API is open on the local network (see rest_AUTH() in
 * components/networking/restapi.c), so there is no key to store or send.
 */
'use strict';

const AT = {
  async request(method, path, body) {
    const opt = { method: method, headers: {} };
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
      const msg = (data && data.error) || ('HTTP ' + r.status);
      const err = new Error(msg);
      err.status = r.status;
      throw err;
    }
    return data;
  },
  get(path) { return this.request('GET', path); },
  put(path, body) { return this.request('PUT', path, body); }
};
