'use strict';
/*
 * The DOM API over the 9P tree - the old world's side of the bridge.
 *
 * A page's JavaScript keeps writing `el.textContent = ...`,
 * `parent.appendChild(document.createElement('li'))`, and so on; this
 * shim turns each into tree operations. The page sees a synchronous
 * DOM: reads come from a mirror, writes are queued and applied in
 * order, and a parked `.wait` re-reads the tree so changes made by
 * other writers reach the page.
 *
 * Elements are addressed by `#<uid>` (a stable step in the path
 * grammar), not by `tag[n]`: removing a sibling renumbers the names,
 * the uids do not.
 *
 * Covered: getElementById, querySelector(All) over tag/.class/#id,
 * createElement, createTextNode, appendChild, insertBefore (append
 * only), removeChild, remove, textContent, className, classList, style,
 * add/removeEventListener.
 * Not covered: attributes other than id/class/style, moving a live
 * element, innerHTML, fetch/XHR, layout queries, forms, modules.
 */

const { P9, P9Error, OREAD, OWRITE } = require('./p9');

const cssname = (k) => k.replace(/[A-Z]/g, (m) => '-' + m.toLowerCase());

class Element {
  constructor(dom, tag) {
    this.dom = dom;
    this._tag = String(tag).toLowerCase();
    this.tagName = this._tag.toUpperCase();
    this.parts = null;		/* display path, from the listing */
    this.ref = null;		/* stable path: parent ref + #uid */
    this._uid = null;
    this._attrs = new Map();
    this._text = '';
    this._kids = [];
    this._parent = null;
    this._listeners = Object.create(null);
    this._styleProxy = null;
    this._pumping = false;
    this._dead = false;
  }

  /* ---------- attributes ---------- */

  get id() { return this._attrs.get('id') || ''; }
  set id(v) { this.setAttribute('id', v); }

  get className() { return this._attrs.get('class') || ''; }
  set className(v) { this.setAttribute('class', v); }

  get classList() {
    const el = this;
    const has = (c) => el.className.split(/\s+/).filter(Boolean).includes(c);
    return {
      contains: (c) => has(c),
      add(c) { if (!has(c)) el.className = (el.className + ' ' + c).trim(); },
      remove(c) {
        if (has(c)) el.className = el.className.split(/\s+/).filter((x) => x && x !== c).join(' ');
      },
      toggle(c) { if (has(c)) { this.remove(c); return false; } this.add(c); return true; },
    };
  }

  get style() {
    if (this._styleProxy) return this._styleProxy;
    const el = this;
    const map = new Map();
    for (const part of (el.getAttribute('style') || '').split(';')) {
      const i = part.indexOf(':');
      if (i > 0) map.set(part.slice(0, i).trim(), part.slice(i + 1).trim());
    }
    const flush = () => {
      el.setAttribute('style', [...map].map(([k, v]) => k + ': ' + v).join('; '));
    };
    el._styleProxy = new Proxy(map, {
      get(t, k) {
        if (k === 'cssText') return [...t].map(([a, b]) => a + ': ' + b).join('; ');
        if (k === 'setProperty') return (n, v) => { t.set(n, String(v)); flush(); };
        if (k === 'removeProperty') return (n) => { t.delete(n); flush(); };
        return typeof t.get === 'function' ? t.get(k) : t[k];
      },
      set(t, k, v) { t.set(cssname(String(k)), String(v)); flush(); return true; },
    });
    return el._styleProxy;
  }

  getAttribute(n) {
    return this._attrs.has(n) ? this._attrs.get(n) : null;
  }

  hasAttribute(n) { return this._attrs.has(n); }

  setAttribute(n, v) {
    n = String(n);
    v = String(v);
    this._attrs.set(n, v);
    if (n === 'id' && this._uid) this.dom.byId.set(v, this);
    if (this.ref) this.dom.setAttr(this.ref, n, v);
  }

  removeAttribute(n) {
    const old = this._attrs.get(n);
    this._attrs.delete(n);
    if (n === 'id' && old && this.dom.byId.get(old) === this) this.dom.byId.delete(old);
    if (this.ref) this.dom.removeAttr(this.ref, n);
  }

  /* attributes as a plain object, for scripts that iterate */
  get attributes() {
    return [...this._attrs].map(([name, value]) => ({ name, value }));
  }

  /* ---------- text ---------- */

  get textContent() { return this._text; }
  set textContent(v) {
    this._text = String(v);
    const kids = this._kids.slice();
    this._kids = [];
    for (const k of kids) this.dom.queueRemove(k);
    if (this.ref) this.dom.writeText([...this.ref, 'text()'], this._text);
  }

  get innerHTML() { return this._kids.map((k) => k.outerHTML).join(''); }
  set innerHTML(v) {
    if (!this.ref) throw new Error('innerHTML on a detached node');
    this.dom.writeHtml(this.ref, String(v));
  }

  get outerHTML() {
    const attrs = [...this._attrs].map(([n, v]) => ` ${n}="${String(v).replace(/"/g, '&quot;')}"`).join('');
    const text = this._text ? this._text.replace(/&/g, '&amp;').replace(/</g, '&lt;') : '';
    const voidtag = ['br', 'hr', 'img', 'input', 'meta', 'link'].includes(this._tag);
    if (voidtag) return `<${this._tag}${attrs}>`;
    return `<${this._tag}${attrs}>${text}${this.innerHTML}</${this._tag}>`;
  }

  get innerText() { return this._text; }
  set innerText(v) { this.textContent = v; }

  get nodeValue() { return this._text; }
  set nodeValue(v) { this.textContent = v; }

  /* ---------- children ---------- */

  get children() { return this._kids.slice(); }
  get childNodes() { return this._kids.slice(); }
  get firstChild() { return this._kids[0] || null; }
  get lastChild() { return this._kids[this._kids.length - 1] || null; }
  get parentNode() { return this._parent; }

  appendChild(c) {
    if (c && c._textonly) {
      this.textContent = this._text + c._text;
      return c;
    }
    if (!c || !(c instanceof Element)) throw new Error('appendChild: not an element');
    if (c === this) throw new Error('appendChild: self');
    if (!this.ref) throw new Error('appendChild: parent is detached');
    if (c.ref) {
      /* a live node: move it, the uid reference stays the same */
      if (c._parent) {
        const i = c._parent._kids.indexOf(c);
        if (i >= 0) c._parent._kids.splice(i, 1);
      }
      this._kids.push(c);
      c._parent = this;
      c.dom.queueMove(c, this.dom.refPath(this.ref));
      return c;
    }
    this._kids.push(c);
    c._parent = this;
    this.dom.attachTree(this.ref, c);
    return c;
  }

  insertBefore(c, ref) {
    /* the server appends; without a move operation, treat this as append */
    return this.appendChild(c);
  }

  removeChild(c) {
    const i = this._kids.indexOf(c);
    if (i < 0) throw new Error('removeChild: not a child');
    this._kids.splice(i, 1);
    c._parent = null;
    if (c.ref) this.dom.queueRemove(c);
    return c;
  }

  remove() {
    if (this._parent) this._parent.removeChild(this);
  }

  /* ---------- events ---------- */

  addEventListener(type, fn) {
    (this._listeners[type] || (this._listeners[type] = [])).push(fn);
    if (this.ref) this.dom.pump(this);
    return undefined;
  }

  removeEventListener(type, fn) {
    const l = this._listeners[type];
    if (!l) return;
    const i = l.indexOf(fn);
    if (i >= 0) l.splice(i, 1);
  }

  dispatch(type, data) {
    for (const fn of this._listeners[type] || [])
      try { fn({ type, target: this, data }); }
      catch (e) { console.error('dom9: handler:', e.message); }
  }
}

class Dom {
  constructor(p9, root) {
    this.p9 = p9;
    this.root = root;
    this.all = [];
    this.byId = new Map();
    this.byUid = new Map();
    this.body = null;
    this.queue = Promise.resolve();
    this.document = null;
  }

  static async open(addr) {
    let host = addr, port = 5642;
    const m = /^(.*)[!:]([0-9]+)$/.exec(addr);
    if (m) { host = m[1]; port = Number(m[2]); }
    const p9 = await P9.connect(host, port);
    await p9.version(8192);
    const root = p9.newfid();
    await p9.attach(root);
    return new Dom(p9, root);
  }

  /* ---------- raw tree access ---------- */

  async walkTo(parts) {
    const fid = this.p9.newfid();
    const n = await this.p9.walk(this.root, parts, fid);
    if (n !== parts.length) {
      await this.p9.clunk(fid).catch(() => {});
      throw new P9Error('no such node: ' + parts.join('/'));
    }
    return fid;
  }

  async readText(parts) {
    const fid = await this.walkTo(parts);
    await this.p9.open(fid, OREAD);
    let off = 0;
    const chunks = [];
    for (;;) {
      const d = await this.p9.read(fid, 8192, off);
      if (!d.length) break;
      chunks.push(d);
      off += d.length;
    }
    await this.p9.clunk(fid);
    return Buffer.concat(chunks).toString('utf8');
  }

  async dirNames(parts) {
    const fid = await this.walkTo(parts);
    await this.p9.open(fid, OREAD);
    const ents = await this.p9.readdir(fid);
    await this.p9.clunk(fid);
    return ents.map((e) => e.name);
  }

  async readAttrs(parts) {
    const out = new Map();
    let names;
    try { names = await this.dirNames(parts); }
    catch (e) { return out; }
    for (const nm of names) {
      if (nm[0] !== '@') continue;
      try {
        let v = await this.readText([...parts, nm]);
        if (v.endsWith('\n')) v = v.slice(0, -1);
        out.set(nm.slice(1), v);
      } catch (e) { /* raced with a removal */ }
    }
    return out;
  }

  async getAttr(parts, name) {
    try { return await this.readText([...parts, '@' + name]); }
    catch (e) { return null; }
  }

  /* ---------- writes, in order ---------- */

  writeText(parts, s) {
    this.queue = this.queue
      .then(() => this.writeTextNow(parts, s))
      .catch((e) => console.error('dom9: write:', e.message));
    return this.queue;
  }

  async writeTextNow(parts, s) {
    const fid = await this.walkTo(parts);
    await this.p9.open(fid, OWRITE);
    await this.p9.write(fid, Buffer.from(String(s), 'utf8'), 0);
    await this.p9.clunk(fid);
  }

  setAttr(parts, name, value) {
    this.queue = this.queue
      .then(() => this.setAttrNow(parts, name, value))
      .catch((e) => console.error('dom9: attr:', e.message));
    return this.queue;
  }

  async setAttrNow(parts, name, value) {
    try {
      await this.writeTextNow([...parts, '@' + name], value);
      return;
    } catch (e) {
      if (!/no attribute|does not exist|no such node/i.test(String(e.message))) throw e;
    }
    const fid = await this.walkTo(parts);
    await this.p9.create(fid, '@' + name, 0o666, OWRITE);
    await this.p9.write(fid, Buffer.from(String(value), 'utf8'), 0);
    await this.p9.clunk(fid);
  }

  flush() { return this.queue; }

  refPath(ref) { return ref.join('/'); }

  writeHtml(ref, s) {
    this.queue = this.queue
      .then(() => this.writeTextNow([...ref, '.html'], s))
      .catch((e) => console.error('dom9: html:', e.message));
    return this.queue;
  }

  removeAttr(ref, name) {
    this.queue = this.queue
      .then(async () => {
        const fid = await this.walkTo([...ref, '@' + name]);
        await this.p9.remove(fid);
      })
      .catch((e) => console.error('dom9: rmattr:', e.message));
    return this.queue;
  }

  queueMove(el, dst) {
    this.queue = this.queue
      .then(() => this.writeTextNow([...el.ref, '.move'], dst))
      .catch((e) => console.error('dom9: move:', e.message));
    return this.queue;
  }

  /* ---------- attaching and creating ---------- */

  attach(e, parts, ref, uid) {
    e.parts = parts;
    e.ref = ref;
    if (uid != null) e._uid = String(uid);
    this.all.push(e);
    const id = e.getAttribute('id');
    if (id) this.byId.set(id, e);
    if (e._uid) this.byUid.set(e._uid, e);
  }

  /* a detached subtree: give it refs, then create it on the server */
  attachTree(parentRef, el) {
    el.ref = null;		/* assigned from the create reply */
    this.all.push(el);
    if (el.getAttribute('id')) this.byId.set(el.getAttribute('id'), el);
    for (const k of el._kids) this.attachPending(k);
    this.queueCreate(parentRef, el);
  }

  attachPending(el) {
    this.all.push(el);
    if (el.getAttribute('id')) this.byId.set(el.getAttribute('id'), el);
    for (const k of el._kids) this.attachPending(k);
  }

  queueCreate(parentRef, el) {
    this.queue = this.queue
      .then(() => this.createNode(parentRef, el))
      .catch((e) => console.error('dom9: create:', e.message));
    return this.queue;
  }

  async createNode(parentRef, el) {
    const fid = await this.walkTo(parentRef);
    const q = await this.p9.create(fid, el._tag, 0o666, OWRITE);
    await this.p9.clunk(fid);
    el._uid = q.path.toString(16);	/* #uid is hex, like .uid */
    el.ref = [...parentRef, '#' + el._uid];
    this.byUid.set(el._uid, el);
    if (el._text) await this.writeTextNow([...el.ref, 'text()'], el._text);
    for (const [n, v] of el._attrs)
      await this.setAttrNow(el.ref, n, v);
    for (const k of el._kids)
      await this.createNode(el.ref, k);
  }

  queueRemove(el) {
    const ref = el.ref;
    el.ref = null;
    this.dropTree(el);
    if (ref === null)
      return this.queue;
    this.queue = this.queue
      .then(async () => {
        const fid = await this.walkTo(ref);
        await this.p9.remove(fid);	/* remove clunks the fid */
      })
      .catch((e) => console.error('dom9: remove:', e.message));
    return this.queue;
  }

  dropTree(el) {
    el._dead = true;
    const i = this.all.indexOf(el);
    if (i >= 0) this.all.splice(i, 1);
    const id = el.getAttribute('id');
    if (id && this.byId.get(id) === el) this.byId.delete(id);
    if (el._uid && this.byUid.get(el._uid) === el) this.byUid.delete(el._uid);
    for (const k of el._kids) this.dropTree(k);
  }

  /* ---------- selectors ---------- */

  match(e, sel) {
    sel = sel.trim();
    if (!sel) return false;
    if (sel.startsWith('#')) return e.id === sel.slice(1);
    if (sel.startsWith('.')) return e.className.split(/\s+/).includes(sel.slice(1));
    let tag = sel, id = null, cls = null;
    const ih = sel.indexOf('#'), ic = sel.indexOf('.');
    if (ih >= 0) { tag = sel.slice(0, ih); const rest = sel.slice(ih + 1); const d = rest.indexOf('.'); id = d < 0 ? rest : rest.slice(0, d); if (d >= 0) cls = rest.slice(d + 1); }
    else if (ic >= 0) { tag = sel.slice(0, ic); cls = sel.slice(ic + 1); }
    if (tag && e.tagName !== tag.toUpperCase()) return false;
    if (id !== null && e.id !== id) return false;
    if (cls !== null && !e.className.split(/\s+/).includes(cls)) return false;
    return true;
  }

  makeDocument() {
    const dom = this;
    return {
      getElementById: (id) => dom.byId.get(id) || null,
      querySelector: (sel) => dom.all.find((e) => dom.match(e, sel)) || null,
      querySelectorAll: (sel) => dom.all.filter((e) => dom.match(e, sel)),
      createElement: (tag) => new Element(dom, tag),
      createTextNode: (s) => ({ _textonly: true, _text: String(s) }),
      get body() { return dom.body; },
      get documentElement() { return dom.body; },
      get title() { return ''; },
    };
  }

  /* ---------- index ---------- */

  async build() {
    const root = ['body'];
    const text = await this.readText([...root, 'text()']).catch(() => '');
    const uid = (await this.readText([...root, '.uid'])).trim().replace(/^0x/, '');
    this.body = new Element(this, 'body');
    this.body._text = text;
    this.body._attrs = await this.readAttrs(root);
    this.attach(this.body, root, ['body'], uid);
    await this.walkChildren(this.body);
    this.document = this.makeDocument();
  }

  async walkChildren(parent) {
    let names;
    try { names = await this.dirNames(parent.ref); }
    catch (e) { return; }
    for (const name of names) {
      if (name[0] === '.' || name === 'text()' || name === 'style') continue;
      const p = [...parent.parts, name];
      let tag, uid;
      try {
        tag = (await this.readText([...parent.ref, name, '.tag'])).trim();
        uid = (await this.readText([...parent.ref, name, '.uid'])).trim().replace(/^0x/, '');
      } catch (e) { continue; }
      const e = new Element(this, tag);
      e._attrs = await this.readAttrs([...parent.ref, name]);
      e._text = await this.readText([...parent.ref, name, 'text()']).catch(() => '');
      e.parts = p;
      e.ref = [...parent.ref, '#' + uid];
      e._parent = parent;
      parent._kids.push(e);
      this.attach(e, p, e.ref, uid);
      await this.walkChildren(e);
    }
  }

  /* ---------- live sync ---------- */

  startSync() {
    (async () => {
      const fid = await this.walkTo([...this.body.ref, '.wait']);
      await this.p9.open(fid, OREAD);
      for (;;) {
        const d = await this.p9.read(fid, 64, 0);
        if (!d.length) break;
        this.queue = this.queue
          .then(() => this.resync())
          .catch((e) => console.error('dom9: sync:', e.message));
        await this.queue;
      }
    })().catch((e) => console.error('dom9: wait:', e.message));
  }

  async resync() {
    const seen = new Set([this.body._uid]);
    const walk = async (parent) => {
      let names;
      try { names = await this.dirNames(parent.ref); }
      catch (e) { return; }
      const kids = [];
      for (const name of names) {
        if (name[0] === '.' || name === 'text()' || name === 'style') continue;
        let tag, uid;
        try {
          tag = (await this.readText([...parent.ref, name, '.tag'])).trim();
          uid = (await this.readText([...parent.ref, name, '.uid'])).trim().replace(/^0x/, '');
        } catch (e) { continue; }
        seen.add(uid);
        let e = this.byUid.get(uid);
        if (!e) {
          e = new Element(this, tag);
          e._parent = parent;
          e.ref = [...parent.ref, '#' + uid];
          e.parts = [...parent.parts, name];
          this.attach(e, e.parts, e.ref, uid);
        } else {
          e.ref = [...parent.ref, '#' + uid];
          e.parts = [...parent.parts, name];
          e._tag = tag.toLowerCase();
          e.tagName = tag.toUpperCase();
        }
        e._attrs = await this.readAttrs([...parent.ref, name]);
        e._text = await this.readText([...parent.ref, name, 'text()']).catch(() => '');
        kids.push(e);
        await walk(e);
      }
      parent._kids = kids;
    };
    await walk(this.body);
    for (const e of this.all.slice()) {
      if (e === this.body || !e._uid) continue;
      if (!seen.has(e._uid)) this.dropTree(e);
    }
  }

  /* ---------- events ---------- */

  pump(el) {
    if (el._pumping || !el.ref) return;
    el._pumping = true;
    (async () => {
      const fid = await this.walkTo([...el.ref, '.event']);
      await this.p9.open(fid, OREAD);
      for (;;) {
        const d = await this.p9.read(fid, 256, 0);
        if (!d.length) break;
        const s = d.toString('utf8').trim();
        const type = s.split(/\s+/)[0] || 'event';
        el.dispatch(type, s);
      }
    })().catch((e) => { el._pumping = false; console.error('dom9: pump:', e.message); });
  }
}

module.exports = { Dom, Element };
