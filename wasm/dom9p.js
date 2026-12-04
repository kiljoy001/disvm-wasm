/*
 * The JavaScript /dom 9P2000 server.
 *
 * It is the whole browser-side file system: html/body/div[1] with a
 * span[1]/text, button[1]/text and button[1]/event.  The C runner
 * mounts it over #D/transport and walks it with devmnt, so the DOM is a
 * real 9P tree and no XPath exists inside the applet.
 *
 * Plain script: a page includes it, a worker importScripts() it, and
 * node require()s it.  The interface is createDom9P():
 *
 *   handle(bytes, send)   dispatch one T-message; send(reply) may be
 *                         called later (a read of an event file waits
 *                         for a click)
 *   click()               deliver one click to a waiting read
 *   text                  current text of the counter
 */
(function (root, factory) {
	if (typeof module === 'object' && module.exports)
		module.exports = factory();
	else
		root.createDom9P = factory();
})(typeof self !== 'undefined' ? self : this, function () {
	'use strict';

	var Tversion = 100, Rversion = 101, Tattach = 104, Rattach = 105,
	    Rerror = 107, Tflush = 108, Rflush = 109, Twalk = 110, Rwalk = 111,
	    Topen = 112, Ropen = 113, Tread = 116, Rread = 117, Twrite = 118,
	    Rwrite = 119, Tclunk = 120, Rclunk = 121, Tstat = 124, Rstat = 125;
	var QTDIR = 0x80;
	var MAX = 65536;

	function utf8(s) {
		return Array.from(new TextEncoder().encode(s));
	}
	function u16(b, v) { b.push(v & 255, (v >> 8) & 255); }
	function u32(b, v) { b.push(v & 255, (v >>> 8) & 255, (v >>> 16) & 255, (v >>> 24) & 255); }
	function u64(b, v) { u32(b, v >>> 0); u32(b, Math.floor(v / 4294967296)); }
	function g16(p) { return p.b[p.i++] | (p.b[p.i++] << 8); }
	function g32(p) {
		var v = p.b[p.i] | (p.b[p.i+1] << 8) | (p.b[p.i+2] << 16) | (p.b[p.i+3] << 24);
		p.i += 4;
		return v >>> 0;
	}
	function g64(p) {
		var lo = g32(p), hi = g32(p);
		return hi * 4294967296 + lo;
	}
	function gstr(p) {
		var n = g16(p), s = '';
		for (var i = 0; i < n; i++)
			s += String.fromCharCode(p.b[p.i++]);
		return decodeURIComponent(escape(s));
	}
	function str(b, s) {
		var a = utf8(s);
		u16(b, a.length);
		for (var i = 0; i < a.length; i++)
			b.push(a[i]);
	}
	function qid(b, n) {
		b.push(n.dir ? QTDIR : 0);
		u32(b, 0);
		u64(b, n.qid);
	}
	function msg(type, tag, body) {
		var b = [];
		u32(b, 0);
		b.push(type);
		u16(b, tag);
		for (var i = 0; i < body.length; i++)
			b.push(body[i]);
		var size = b.length;
		b[0] = size & 255; b[1] = (size >> 8) & 255;
		b[2] = (size >> 16) & 255; b[3] = (size >> 24) & 255;
		return Uint8Array.from(b);
	}

	function createDom9P() {
		var fids = {}, nextqid = 1, pending = null, clicks = [], budget = Infinity;
		var doc = { text: '0' };

		function node(name, dir, parent) {
			var n = { name: name, dir: dir, qid: nextqid++, kids: [] };
			if (parent)
				parent.kids.push(n);
			return n;
		}
		function child(n, name) {
			for (var i = 0; i < n.kids.length; i++)
				if (n.kids[i].name === name)
					return n.kids[i];
			return null;
		}

		var root = node('dom', true, null);
		var html = node('html', true, root);
		var body = node('body', true, html);
		var div = node('div[1]', true, body);
		var span = node('span[1]', true, div);
		var text = node('text', false, span);
		var button = node('button[1]', true, div);
		var btext = node('text', false, button);
		var event = node('event', false, button);
		event.event = true;
		text.doc = btext.doc = doc;

		function len(n) {
			return n.doc ? utf8(n.doc.text).length : 0;
		}
		function qidOf(n) { return { dir: n.dir, qid: n.qid }; }

		function stat(n) {
			var b = [], name = utf8(n.name), uid = utf8('browser');
			var body = 2 + 4 + 13 + 4 + 4 + 4 + 8 +
				(2 + name.length) + (2 + uid.length) * 3;
			u16(b, body);
			u16(b, 0);
			u32(b, 0);
			qid(b, n);
			u32(b, n.dir ? 0x800001ED : 0x124);
			u32(b, 0);
			u32(b, 0);
			u64(b, len(n));
			str(b, n.name);
			str(b, 'browser');
			str(b, 'browser');
			str(b, 'browser');
			return b;
		}

		function replyError(tag, why, send) {
			var b = [];
			str(b, why);
			send(msg(Rerror, tag, b));
		}

		function replyRead(tag, data, off, count) {
			var d = data.slice(off, off + count);
			var b = [];
			u32(b, d.length);
			for (var i = 0; i < d.length; i++)
				b.push(d[i]);
			return msg(Rread, tag, b);
		}

		function handle(bytes, send) {
			var p = { b: bytes, i: 4 };
			var type = bytes[p.i++];
			var tag = g16(p);
			var fid, f, nn, i, names, child2, qids;

			switch (type) {
			case Tversion:
				var msize = g32(p);
				gstr(p);		/* version */
				var rb = [];
				u32(rb, Math.min(msize || MAX, MAX));
				str(rb, '9P2000');
				send(msg(Rversion, tag, rb));
				return;
			case Tattach:
				fid = g32(p); g32(p); gstr(p); gstr(p);
				fids[fid] = { node: root, open: false };
				var ab = [];
				qid(ab, root);
				send(msg(Rattach, tag, ab));
				return;
			case Twalk:
				fid = g32(p);
				var newfid = g32(p);
				nn = g16(p);
				names = [];
				for (i = 0; i < nn; i++)
					names.push(gstr(p));
				f = fids[fid];
				if (!f) { replyError(tag, 'unknown fid', send); return; }
				var cur = f.node, got = [];
				for (i = 0; i < names.length; i++) {
					if (!cur.dir)
						break;
					child2 = child(cur, names[i]);
					if (!child2)
						break;
					cur = child2;
					got.push(qidOf(child2));
				}
				var wb = [];
				u16(wb, got.length);
				for (i = 0; i < got.length; i++)
					qid(wb, got[i]);
				if (got.length === names.length)
					fids[newfid] = { node: cur, open: false };
				if (typeof process !== 'undefined' && process.env.DBG) console.error('Rwalk n='+got.length+' bytes='+wb.length); send(msg(Rwalk, tag, wb));
				return;
			case Topen:
				fid = g32(p); g32(p);	/* mode */
				f = fids[fid];
				if (!f) { replyError(tag, 'unknown fid', send); return; }
				f.open = true;
				var ob = [];
				qid(ob, f.node);
				u32(ob, MAX - 24);
				send(msg(Ropen, tag, ob));
				return;
			case Tread:
				fid = g32(p);
				var off = g64(p), count = g32(p);
				f = fids[fid];
				if (!f || !f.open) { replyError(tag, 'fid is not open', send); return; }
				if (f.node.event) {
					if (clicks.length) {
						send(replyRead(tag, utf8(clicks.shift()), 0, count));
						return;
					}
					if (budget !== Infinity) {
						if (budget > 0) {
							budget--;
							send(replyRead(tag, utf8('click\n'), 0, count));
						} else
							send(replyRead(tag, [], 0, count));
						return;
					}
					pending = { tag: tag, count: count, send: send };
					return;
				}
				if (f.node.doc) {
					send(replyRead(tag, utf8(f.node.doc.text), off, count));
					return;
				}
				replyError(tag, 'not a text file', send);
				return;
			case Twrite:
				fid = g32(p);
				g64(p);			/* offset */
				var n = g32(p);
				var data = [];
				for (i = 0; i < n; i++)
					data.push(bytes[p.i++]);
				f = fids[fid];
				if (!f || !f.node.doc) { replyError(tag, 'not a text file', send); return; }
				f.node.doc.text = new TextDecoder().decode(Uint8Array.from(data));
				var wb2 = [];
				u32(wb2, n);
				send(msg(Rwrite, tag, wb2));
				return;
			case Tstat:
				fid = g32(p);
				f = fids[fid];
				if (!f) { replyError(tag, 'unknown fid', send); return; }
				var sb = stat(f.node), rb2 = [];
				u16(rb2, sb.length);
				for (i = 0; i < sb.length; i++)
					rb2.push(sb[i]);
				send(msg(Rstat, tag, rb2));
				return;
			case Tclunk:
				fid = g32(p);
				delete fids[fid];
				send(msg(Rclunk, tag, []));
				return;
			case Tflush:
				g16(p);
				send(msg(Rflush, tag, []));
				return;
			default:
				replyError(tag, 'unsupported operation', send);
				return;
			}
		}

		return {
			handle: handle,
			click: function () {
				if (pending) {
					var q = pending;
					pending = null;
					q.send(replyRead(q.tag, utf8('click\n'), 0, q.count));
					return;
				}
				if (clicks.length < 8)
					clicks.push('click\n');
			},
			setEventBudget: function (n) { budget = n; },
			get text() { return doc.text; },
			set text(v) { doc.text = String(v); },
			root: root
		};
	}

	return createDom9P;
});
