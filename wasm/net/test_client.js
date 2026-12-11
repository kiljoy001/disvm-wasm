#!/usr/bin/env node
/*
 * A 9P2000 client for the backplane, so the transport can be exercised
 * without a Plan 9 machine in the loop.  It does what mount(4) does:
 * version, attach, walk, open, read, write.
 *
 *   node wasm/net/test_client.js [host] [port]
 */
'use strict';

const net = require('net');

const HOST = process.argv[2] || '127.0.0.1';
const PORT = Number(process.argv[3] || 5640);

const Tversion = 100, Rversion = 101;
const Tattach = 104, Rattach = 105;
const Twalk = 110, Rwalk = 111;
const Topen = 112, Ropen = 113;
const Tread = 116, Rread = 117;
const Twrite = 118, Rwrite = 119;
const Tclunk = 120, Rclunk = 121;
const Rerror = 107;

const OREAD = 0, OWRITE = 1;
const NOFID = 0xffffffff;

class P9 {
	constructor(sock) {
		this.sock = sock;
		this.buf = Buffer.alloc(0);
		this.tag = 0;
		this.waiting = new Map();
		sock.on('data', (d) => {
			this.buf = Buffer.concat([this.buf, d]);
			for (;;) {
				if (this.buf.length < 4) return;
				const n = this.buf.readUInt32LE(0);
				if (this.buf.length < n) return;
				const msg = this.buf.subarray(0, n);
				this.buf = this.buf.subarray(n);
				this.dispatch(msg);
			}
		});
	}

	dispatch(msg) {
		const type = msg[4];
		const tag = msg.readUInt16LE(5);
		const p = { type, body: msg.subarray(7), off: 0 };
		const w = this.waiting.get(tag);
		if (!w) return;
		this.waiting.delete(tag);
		if (type === Rerror) {
			w.reject(new Error(rdstr(p)));
		} else {
			w.resolve(p);
		}
	}

	send(type, body) {
		const tag = ++this.tag;
		const n = 7 + body.length;
		const h = Buffer.alloc(7);
		h.writeUInt32LE(n, 0);
		h[4] = type;
		h.writeUInt16LE(tag, 5);
		return new Promise((resolve, reject) => {
			this.waiting.set(tag, { resolve, reject });
			this.sock.write(Buffer.concat([h, body]));
		});
	}
}

const u8 = (v) => Buffer.from([v]);
const u16 = (v) => { const b = Buffer.alloc(2); b.writeUInt16LE(v, 0); return b; };
const u32 = (v) => { const b = Buffer.alloc(4); b.writeUInt32LE(v >>> 0, 0); return b; };
const u64 = (v) => { const b = Buffer.alloc(8); b.writeBigUInt64LE(BigInt(v), 0); return b; };
const str = (s) => Buffer.concat([u16(Buffer.byteLength(s)), Buffer.from(s, 'utf8')]);
const rd8 = (p) => p.body[p.off++];
const rd16 = (p) => { const v = p.body.readUInt16LE(p.off); p.off += 2; return v; };
const rd32 = (p) => { const v = p.body.readUInt32LE(p.off); p.off += 4; return v; };
function rdstr(p) { const n = rd16(p); const s = p.body.subarray(p.off, p.off + n).toString('utf8'); p.off += n; return s; }
function rdqid(p) { return { type: rd8(p), vers: rd32(p), path: p.body.readBigUInt64LE(p.off) }; p.off += 8; }

async function main() {
	const sock = net.connect(PORT, HOST);
	await new Promise((r, j) => { sock.once('connect', r); sock.once('error', j); });
	const c = new P9(sock);

	let p = await c.send(Tversion, Buffer.concat([u32(8192), str('9P2000')]));
	const msize = rd32(p);
	console.log('version: msize=%d %s', msize, rdstr(p));

	p = await c.send(Tattach, Buffer.concat([u32(0), u32(NOFID), str('none'), str('')]));
	console.log('attach:  qid path=%s', rdqid(p).path);

	let nextfid = 100;
	async function walk(fid, names) {
		const nfid = nextfid++;
		const body = Buffer.concat([u32(fid), u32(nfid), u16(names.length), ...names.map(str)]);
		const r = await c.send(Twalk, body);
		const nq = rd16(r);
		for (let i = 0; i < nq; i++) rdqid(r);
		if (nq !== names.length) throw new Error('walk ' + names.join('/') + ': ' + nq);
		return nfid;
	}
	async function open(fid, mode) { await c.send(Topen, Buffer.concat([u32(fid), u8(mode)])); return fid; }
	async function read(fid, off, n) {
		const r = await c.send(Tread, Buffer.concat([u32(fid), u64(off), u32(n)]));
		const k = rd32(r);
		return { data: r.body.subarray(r.off, r.off + k), more: k === n };
	}
	async function write(fid, off, data) {
		const r = await c.send(Twrite, Buffer.concat([u32(fid), u64(off), u32(data.length), data]));
		return rd32(r);
	}

	const ct = await open(await walk(0, ['count', 'text']), OREAD);
	let r = await read(ct, 0, 100);
	console.log('count:   %j', r.data.toString());

	/* park a read on the event and complete it from another fid */
	const ev = await open(await walk(0, ['inc', 'event']), OREAD);
	const blocked = c.send(Tread, Buffer.concat([u32(ev), u64(0), u32(64)]));
	const evw = await open(await walk(0, ['inc', 'event']), OWRITE);
	const nw = await write(evw, 0, Buffer.from('click\n'));
	const rr = await blocked;
	console.log('write:   %d bytes; reader got %j', nw, rr.body.subarray(rr.off + 4, rr.off + 4 + rr.body.readUInt32LE(rr.off)).toString());

	r = await read(ct, 0, 100);
	console.log('count:   %j', r.data.toString());

	const cw = await open(await walk(0, ['count', 'text']), OWRITE);
	await write(cw, 0, Buffer.from('42'));
	r = await read(ct, 0, 100);
	console.log('set:     %j', r.data.toString());

	const sfr = await walk(0, ['screen']);
	await open(sfr, OREAD);
	r = await read(sfr, 0, 16);
	const px = r.data;
	console.log('screen:  %d bytes, first pixel %d,%d,%d,%d', px.length, px[0], px[1], px[2], px[3]);

	sock.end();
}

main().catch((e) => { console.error('FAIL:', e.message); process.exit(1); });
