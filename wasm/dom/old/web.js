'use strict';
/*
 * fetch() through the client's web namespace, not the host's network.
 *
 * The page talks to an *exported webfs*: a 9P tree whose clone/ctl/body
 * files are the HTTP client. A fetch is a clone, a URL written to ctl,
 * and a read of body. What the page can reach is exactly the web mount
 * it was given - the same rule as every other file in this system.
 *
 *	DOMWEB=tcp!192.168.2.202!5647 DOMWEB_BASE=http://192.168.2.2:8000
 */

const { P9, OREAD, OWRITE, ORDWR } = require('./p9');

class Response {
  constructor(status, headers, body, statusText) {
    this.status = status;
    this.statusText = statusText || '';
    this.headers = headers;
    this.body = body;
  }

  get ok() { return this.status >= 200 && this.status < 300; }
  text() { return Promise.resolve(this.body.toString('utf8')); }
  json() { return Promise.resolve(JSON.parse(this.body.toString('utf8'))); }
  arrayBuffer() { return Promise.resolve(this.body); }
}

class Web {
  constructor(p9, root, base) {
    this.p9 = p9;
    this.root = root;
    this.base = base || '';
  }

  static async open(addr, base) {
    addr = String(addr).replace(/^tcp!/, '');	/* Plan 9 address form */
    const m = /^(.*)[!:]([0-9]+)$/.exec(addr);
    if (!m) throw new Error(`web: bad address ${addr}`);
    const p9 = await P9.connect(m[1], Number(m[2]));
    await p9.version(8192);
    const root = p9.newfid();
    await p9.attach(root);
    return new Web(p9, root, base);
  }

  resolve(url) {
    if (/^[a-z][a-z0-9+.-]*:/i.test(url)) return url;
    if (!this.base) throw new Error(`web: relative url ${url} and no base`);
    return this.base.replace(/\/+$/, '') + (url.startsWith('/') ? url : '/' + url);
  }

  async walkTo(parts) {
    const fid = this.p9.newfid();
    const n = await this.p9.walk(this.root, parts, fid);
    if (n !== parts.length) {
      await this.p9.clunk(fid).catch(() => {});
      throw new Error('web: no ' + parts.join('/'));
    }
    return fid;
  }

  async readall(fid) {
    let off = 0;
    const chunks = [];
    for (;;) {
      const d = await this.p9.read(fid, 8192, off);
      if (!d.length) break;
      chunks.push(d);
      off += d.length;
    }
    return Buffer.concat(chunks);
  }

  async file(n, name) {
    try {
      const fid = await this.walkTo([n, name]);
      await this.p9.open(fid, OREAD);
      const body = await this.readall(fid);
      await this.p9.clunk(fid);
      return body;
    } catch (e) {
      return null;
    }
  }

  async request(url, opts = {}) {
    url = this.resolve(url);
    const cf = await this.walkTo(['clone']);
    await this.p9.open(cf, ORDWR);
    let n;
    try {
      n = (await this.p9.read(cf, 32, 0)).toString().trim();
      await this.p9.write(cf, `url ${url}`, 0);
      if (opts.body != null) {
        const pf = await this.walkTo([n, 'postbody']);
        await this.p9.open(pf, OWRITE);
        await this.p9.write(pf, Buffer.from(String(opts.body)), 0);
        await this.p9.clunk(pf);
      }
      const bf = await this.walkTo([n, 'body']);
      await this.p9.open(bf, OREAD);
      const body = await this.readall(bf);
      await this.p9.clunk(bf);
      const headers = {};
      for (const h of ['contenttype', 'contentlength', 'lastmodified', 'server', 'date']) {
        const v = await this.file(n, h);
        if (v != null) headers[h] = v.toString('utf8').trim();
      }
      return new Response(200, headers, body);
    } catch (e) {
      /* webfs reports an HTTP status in the open error: 404 Not Found */
      const m = /^\s*(\d{3})\s*(.*)$/.exec(e.message);
      if (m) {
        const eb = await this.file(n, 'errorbody');
        return new Response(Number(m[1]), {}, eb || Buffer.alloc(0), m[2]);
      }
      throw e;
    } finally {
      await this.p9.clunk(cf).catch(() => {});
    }
  }
}

/* async-only XHR over the same primitive, for old code */
function makeXHR(web) {
  return class XMLHttpRequest {
    constructor() {
      this.readyState = 0;
      this.status = 0;
      this.statusText = '';
      this.responseText = '';
      this.onload = null;
      this.onerror = null;
      this.onreadystatechange = null;
      this._headers = {};
    }
    open(method, url) {
      this._method = method;
      this._url = url;
      this.readyState = 1;
      this._fire();
    }
    setRequestHeader(k, v) { this._headers[k] = v; }
    getResponseHeader(k) { return this._headers[k.toLowerCase()] || null; }
    send(body) {
      web.request(this._url, { body })
        .then((r) => {
          this.status = r.status;
          this.statusText = r.statusText;
          this.responseText = r.body.toString('utf8');
          this._headers = r.headers;
          this.readyState = 4;
          this._fire();
          if (this.onload) this.onload();
        })
        .catch((e) => {
          this.status = 0;
          this.readyState = 4;
          this._fire();
          if (this.onerror) this.onerror(e);
        });
    }
    _fire() { if (this.onreadystatechange) this.onreadystatechange(); }
  };
}

module.exports = { Web, Response, makeXHR };
