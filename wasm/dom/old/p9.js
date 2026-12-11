'use strict';
/*
 * A small 9P2000 client. Enough for the DOM tree: version, attach,
 * walk, open, create, read, write, clunk, and a directory read that
 * decodes stat records.
 *
 * No FUSE, no mount: the DOM is a socket away.
 */

const net = require('net');

const Tversion = 100, Rversion = 101;
const Tattach = 104, Rattach = 105;
const Rerror = 107;
const Tflush = 108;
const Twalk = 110, Rwalk = 111;
const Topen = 112, Ropen = 113;
const Tcreate = 114, Rcreate = 115;
const Tread = 116, Rread = 117;
const Twrite = 118, Rwrite = 119;
const Tclunk = 120, Rclunk = 121;
const Tremove = 122, Rremove = 123;

const OREAD = 0, OWRITE = 1, ORDWR = 2;

class P9Error extends Error {}

/* qid: type[1] vers[4] path[8] */
function qid(b, o) {
  return {
    type: b.readUInt8(o),
    vers: b.readUInt32LE(o + 1),
    path: b.readBigUInt64LE(o + 5),
  };
}

function p8(v) { const b = Buffer.alloc(1); b.writeUInt8(v & 0xff); return b; }
function p16(v) { const b = Buffer.alloc(2); b.writeUInt16LE(v & 0xffff); return b; }
function p32(v) { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0); return b; }
function p64(v) { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(v)); return b; }
function pstr(s) { const d = Buffer.from(s, 'utf8'); return Buffer.concat([p16(d.length), d]); }

function getstr(b, o) {
  const n = b.readUInt16LE(o);
  return { s: b.subarray(o + 2, o + 2 + n).toString('utf8'), e: o + 2 + n };
}

class P9 {
  constructor(sock) {
    this.sock = sock;
    this.buf = Buffer.alloc(0);
    this.pending = new Map();
    this.tag = 1;
    this.fid = 1;
    sock.on('data', (d) => this.ondata(d));
    sock.on('error', () => {});
  }

  static connect(host, port) {
    return new Promise((res, rej) => {
      const s = net.createConnection({ host, port }, () => res(new P9(s)));
      s.once('error', rej);
    });
  }

  ondata(d) {
    this.buf = Buffer.concat([this.buf, d]);
    for (;;) {
      if (this.buf.length < 4) return;
      const n = this.buf.readUInt32LE(0);
      if (n < 7 || this.buf.length < n) return;
      const m = this.buf.subarray(0, n);
      this.buf = this.buf.subarray(n);
      const type = m[4];
      const tag = m.readUInt16LE(5);
      const body = m.subarray(7);
      const p = this.pending.get(tag);
      if (!p) continue;
      this.pending.delete(tag);
      if (type === Rerror) {
        const e = getstr(body, 0).s;
        p.rej(new P9Error(e));
      } else {
        p.res({ type, body });
      }
    }
  }

  rpc(type, body) {
    const tag = this.tag;
    this.tag = (this.tag % 0xfffd) + 1;
    const msg = Buffer.concat([p32(7 + body.length), p8(type), p16(tag), body]);
    return new Promise((res, rej) => {
      this.pending.set(tag, { res, rej });
      this.sock.write(msg);
    });
  }

  newfid() { return this.fid++; }

  async version(msize = 8192) {
    const r = await this.rpc(Tversion, Buffer.concat([p32(msize), pstr('9P2000')]));
    return { msize: r.body.readUInt32LE(0), version: getstr(r.body, 4).s };
  }

  async attach(fid, aname = '', uname = 'none') {
    const r = await this.rpc(Tattach,
      Buffer.concat([p32(fid), p32(0xffffffff), pstr(uname), pstr(aname)]));
    return r.body.subarray(0, 13);	/* qid */
  }

  /* returns the number of components walked; short means it stopped */
  async walk(fid, names, newfid) {
    const body = Buffer.concat([p32(fid), p32(newfid), p16(names.length),
      ...names.map(pstr)]);
    const r = await this.rpc(Twalk, body);
    return r.body.readUInt16LE(0);
  }

  async open(fid, mode) {
    const r = await this.rpc(Topen, Buffer.concat([p32(fid), p8(mode)]));
    return r.body.readUInt32LE(13);	/* iounit */
  }

  async create(fid, name, perm, mode) {
    const r = await this.rpc(Tcreate,
      Buffer.concat([p32(fid), pstr(name), p32(perm), p8(mode)]));
    return qid(r.body, 0);
  }

  /* 9P remove also clunks the fid: do not clunk afterwards */
  async remove(fid) {
    await this.rpc(Tremove, p32(fid));
  }

  async read(fid, count, off = 0) {
    const r = await this.rpc(Tread, Buffer.concat([p32(fid), p64(off), p32(count)]));
    const n = r.body.readUInt32LE(0);
    return r.body.subarray(4, 4 + n);
  }

  async write(fid, data, off = 0) {
    const d = Buffer.isBuffer(data) ? data : Buffer.from(data);
    const r = await this.rpc(Twrite,
      Buffer.concat([p32(fid), p64(off), p32(d.length), d]));
    return r.body.readUInt32LE(0);
  }

  async clunk(fid) {
    await this.rpc(Tclunk, p32(fid));
  }

  /* read a whole directory, decoding stat(5) records */
  async readdir(fid) {
    let off = 0;
    const out = [];
    for (;;) {
      const d = await this.read(fid, 8192, off);
      if (d.length === 0) break;
      off += d.length;
      let o = 0;
      while (o + 2 <= d.length) {
        const size = d.readUInt16LE(o);
        if (size === 0 || o + 2 + size > d.length) break;
        out.push(this.stat(d, o + 2));
        o += 2 + size;
      }
    }
    return out;
  }

  stat(b, o) {
    let p = o;
    p += 2;				/* type */
    p += 4;				/* dev */
    const qid = b.subarray(p, p + 13); p += 13;
    const mode = b.readUInt32LE(p); p += 4;
    p += 4;				/* atime */
    p += 4;				/* mtime */
    const length = Number(b.readBigUInt64LE(p)); p += 8;
    const name = getstr(b, p); p = name.e;
    const uid = getstr(b, p); p = uid.e;
    const gid = getstr(b, p); p = gid.e;
    const muid = getstr(b, p);
    return { name: name.s, mode, length, qid };
  }
}

module.exports = { P9, P9Error, OREAD, OWRITE, ORDWR };
