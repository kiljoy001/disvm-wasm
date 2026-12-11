/*
 * Two connections, one button file.
 *
 * A (who 0) blocks reading /site/1/button.  B (who 1) writes
 * /site/1/button.  A must get Rread with "click\n" while B gets
 * Rwrite; tags are independent and the Rread can precede the Rwrite.
 */
#include <string.h>
#include <stdio.h>
#include "p9.h"

/*
 * Two tiny buffer channels, kept separate so the same code can be used
 * from the client and server side.
 */
typedef struct Bufchan Bufchan;
struct Bufchan {
	uchar	b[65536];
	long	len;
};

static long
breadbuf(P9Chan *c, void *p, long n)
{
	Bufchan *b;
	long k;

	b = c->aux;
	if(b->len == 0)
		return 0;
	k = n < b->len ? n : b->len;
	memcpy(p, b->b, k);
	memmove(b->b, b->b + k, b->len - k);
	b->len -= k;
	return k;
}

static long
bwritebuf(P9Chan *c, const void *p, long n)
{
	Bufchan *b;

	b = c->aux;
	if(b->len + n > (long)sizeof b->b)
		return -1;
	memcpy(b->b + b->len, p, n);
	b->len += n;
	return n;
}

typedef struct Link Link;
struct Link {
	Bufchan	c2s;
	Bufchan	s2c;
	P9Chan	schan;
	P9Conn	conn;
};

static long
srvread(P9Chan *c, void *p, long n)
{
	Link *l = c->aux;
	P9Chan b = { .read = breadbuf, .write = nil, .aux = &l->c2s };
	return breadbuf(&b, p, n);
}

static long
srvwrite(P9Chan *c, const void *p, long n)
{
	Link *l = c->aux;
	P9Chan b = { .read = nil, .write = bwritebuf, .aux = &l->s2c };
	return bwritebuf(&b, p, n);
}

static void
clientsend(Link *l, IxpFcall *fc)
{
	P9Chan c = { .read = nil, .write = bwritebuf, .aux = &l->c2s };
	uchar out[P9_MAXMSG + 4];

	p9_send(&c, fc, out, sizeof out);
}

static int
clientrecv(Link *l, IxpFcall *fc)
{
	P9Chan c = { .read = breadbuf, .write = nil, .aux = &l->s2c };
	uchar in[P9_MAXMSG + 4];

	return p9_recv(&c, fc, in, sizeof in);
}

static int
doreq(Link *l, IxpFcall *fc, IxpFcall *r)
{
	clientsend(l, fc);
	if(p9_serve(&l->conn) != 1)
		return 0;
	return clientrecv(l, r);
}

static int
attach(Link *l)
{
	IxpFcall fc, r;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TVersion;
	fc.hdr.tag = IXP_NOTAG;
	fc.tversion.msize = 8192;
	fc.tversion.version = "9P2000";
	if(!doreq(l, &fc, &r) || r.hdr.type != P9_RVersion)
		return 0;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TAttach;
	fc.hdr.tag = 1;
	fc.hdr.fid = 0;
	fc.tattach.afid = IXP_NOFID;
	fc.tattach.uname = "none";
	fc.tattach.aname = "/";
	return doreq(l, &fc, &r) && r.hdr.type == P9_RAttach;
}

static int
walkto(Link *l, uint32_t fid, uint32_t nfid, char **names, int n, uint16_t tag)
{
	IxpFcall fc, r;
	int i;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TWalk;
	fc.hdr.tag = tag;
	fc.hdr.fid = fid;
	fc.twalk.newfid = nfid;
	fc.twalk.nwname = n;
	for(i = 0; i < n; i++)
		fc.twalk.wname[i] = names[i];
	return doreq(l, &fc, &r) && r.hdr.type == P9_RWalk &&
		r.rwalk.nwqid == n;
}

static int
openfid(Link *l, uint32_t fid, uint8_t mode, uint16_t tag)
{
	IxpFcall fc, r;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TOpen;
	fc.hdr.tag = tag;
	fc.hdr.fid = fid;
	fc.topen.mode = mode;
	return doreq(l, &fc, &r) && r.hdr.type == P9_ROpen;
}

static int
setup(Link *l, char *readsite, char *writesite)
{
	char *button[1];
	char *readpath[2];
	char *writepath[2];

	if(!attach(l))
		return 0;
	readpath[0] = "site";
	readpath[1] = readsite;
	if(!walkto(l, 0, 1, readpath, 2, 2))
		return 0;
	button[0] = "button";
	if(!walkto(l, 1, 2, button, 1, 3))
		return 0;
	if(!openfid(l, 2, P9_OREAD, 4))
		return 0;

	writepath[0] = "site";
	writepath[1] = writesite;
	if(!walkto(l, 0, 3, writepath, 2, 5))
		return 0;
	if(!walkto(l, 3, 4, button, 1, 6))
		return 0;
	if(!openfid(l, 4, P9_OWRITE, 7))
		return 0;
	return 1;
}

int
main(void)
{
	P9Server s;
	Link a, b;
	IxpFcall fc, r;
	int ok;

	p9_server_init(&s);
	memset(&a, 0, sizeof a);
	memset(&b, 0, sizeof b);
	a.schan.read = srvread; a.schan.write = srvwrite; a.schan.aux = &a;
	b.schan.read = srvread; b.schan.write = srvwrite; b.schan.aux = &b;
	if(p9_addconn(&s, &a.conn, &a.schan, 0) < 0)
		return 1;
	if(p9_addconn(&s, &b.conn, &b.schan, 1) < 0)
		return 1;

	/* A reads /site/1/button; B writes it. */
	if(!setup(&a, "1", "0")){
		printf("A setup failed\n");
		return 1;
	}
	if(!setup(&b, "0", "1")){
		printf("B setup failed\n");
		return 1;
	}

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TRead;
	fc.hdr.tag = 10;
	fc.hdr.fid = 2;
	fc.tread.count = 64;
	clientsend(&a, &fc);
	if(p9_serve(&a.conn) != 1)
		return 1;
	printf("pending A read: s2c=%ld\n", a.s2c.len);
	if(a.s2c.len != 0)
		return 1;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TWrite;
	fc.hdr.tag = 20;
	fc.hdr.fid = 4;
	fc.twrite.count = 6;
	fc.twrite.data = "click\n";
	clientsend(&b, &fc);
	if(p9_serve(&b.conn) != 1)
		return 1;

	ok = clientrecv(&a, &r);
	printf("A read: %d type=%d tag=%d n=%u\n", ok, ok ? r.hdr.type : -1,
		ok ? r.hdr.tag : -1, ok ? r.rread.count : 0);
	if(!ok || r.hdr.type != P9_RRead || r.hdr.tag != 10 ||
	    r.rread.count != 6 || memcmp(r.rread.data, "click\n", 6) != 0)
		return 1;

	ok = clientrecv(&b, &r);
	printf("B write: %d type=%d tag=%d n=%u\n", ok, ok ? r.hdr.type : -1,
		ok ? r.hdr.tag : -1, ok ? r.rwrite.count : 0);
	if(!ok || r.hdr.type != P9_RWrite || r.hdr.tag != 20)
		return 1;

	/* Reverse: B reads /site/0/button; A writes it. */
	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TRead;
	fc.hdr.tag = 40;
	fc.hdr.fid = 2;
	fc.tread.count = 64;
	clientsend(&b, &fc);
	p9_serve(&b.conn);
	if(b.s2c.len != 0)
		return 1;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TWrite;
	fc.hdr.tag = 41;
	fc.hdr.fid = 4;
	fc.twrite.count = 6;
	fc.twrite.data = "click\n";
	clientsend(&a, &fc);
	p9_serve(&a.conn);

	ok = clientrecv(&b, &r);
	if(!ok || r.hdr.type != P9_RRead || r.hdr.tag != 40)
		return 1;
	ok = clientrecv(&a, &r);
	if(!ok || r.hdr.type != P9_RWrite || r.hdr.tag != 41)
		return 1;
	printf("reverse: ok\n");

	/* A click with no reader queues; the next read returns at once. */
	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TWrite;
	fc.hdr.tag = 21;
	fc.hdr.fid = 4;
	fc.twrite.count = 6;
	fc.twrite.data = "click\n";
	clientsend(&b, &fc);
	p9_serve(&b.conn);
	clientrecv(&b, &r);

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TRead;
	fc.hdr.tag = 11;
	fc.hdr.fid = 2;
	fc.tread.count = 64;
	clientsend(&a, &fc);
	p9_serve(&a.conn);
	ok = clientrecv(&a, &r);
	printf("queued read: %d tag=%d\n", ok, ok ? r.hdr.tag : -1);
	if(!ok || r.hdr.tag != 11)
		return 1;

	/* Flush a pending read; a later click must not answer it. */
	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TRead;
	fc.hdr.tag = 30;
	fc.hdr.fid = 2;
	fc.tread.count = 64;
	clientsend(&a, &fc);
	p9_serve(&a.conn);

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TFlush;
	fc.hdr.tag = 31;
	fc.tflush.oldtag = 30;
	clientsend(&a, &fc);
	p9_serve(&a.conn);
	ok = clientrecv(&a, &r);
	printf("flush: %d type=%d tag=%d\n", ok, ok ? r.hdr.type : -1,
		ok ? r.hdr.tag : -1);
	if(!ok || r.hdr.type != P9_RFlush || r.hdr.tag != 31)
		return 1;

	memset(&fc, 0, sizeof fc);
	fc.hdr.type = P9_TWrite;
	fc.hdr.tag = 32;
	fc.hdr.fid = 4;
	fc.twrite.count = 6;
	fc.twrite.data = "click\n";
	clientsend(&b, &fc);
	p9_serve(&b.conn);
	clientrecv(&b, &r);
	if(a.s2c.len != 0){
		printf("late reply after flush: %ld bytes\n", a.s2c.len);
		return 1;
	}
	printf("ok\n");
	return 0;
}
