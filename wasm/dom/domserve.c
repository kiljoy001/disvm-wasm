/*
 * domserve - the 9P DOM from DOM-PATH.md, over TCP.
 *
 *	domserve [port] [page.html] [-v]
 *	mount -c tcp!host!port /n/dom
 *	ls /n/dom/body
 *	ls '/n/dom/body&'
 *	cat '/n/dom/body&/p[2]/text()'
 *	echo click > '/n/dom/body/div[@id="app"]/button/.event'
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <ctype.h>
#include <pthread.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "ixp.h"
#include "dom.h"

typedef unsigned char uchar;
#define nil NULL
#define USED(x) ((void)(x))
#define nelem(x) (sizeof(x)/sizeof((x)[0]))

#define NEOF	0
#define MAXFID	128
#define MAXMSG	8192

typedef struct Fid Fid;
struct Fid {
	unsigned	fid;
	Val		val;
	int		open;
	int		used;
	unsigned	genlast;
};

typedef struct Req Req;

typedef struct Conn Conn;
struct Conn {
	int	fd;
	Fid	fids[MAXFID];
	pthread_mutex_t	wlock;	/* replies are interleaved by tag */
	pthread_mutex_t	rlock;	/* parked list */
	Req	*parked;
	int	nref;		/* the reader plus any parked request */
	int	closing;
	Conn	*next;		/* all connections, for the reference scan */
};

struct Req {
	Conn	*c;
	unsigned tag;
	unsigned fid;
	Node	*n;
	unsigned genlast;
	int	kind;		/* VWait or VEvent */
	int	write;
	int	offset;
	int	count;
	int	cancelled;	/* a TFlush took it out of the list */
	uchar	*data;		/* event payload, copied */
	Req	*next;		/* parked list */
};

typedef struct Ev Ev;
struct Ev {
	char	*s;
	int	n;
};

typedef struct Evq Evq;
struct Evq {
	pthread_mutex_t	mu;
	pthread_cond_t	cv;
	Ev		*q[32];
	int		h, t, n;
};

static int	verbose;

static void	flushreq(Conn*, uint16_t);
static pthread_mutex_t domlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t domcv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t evqlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t connlock = PTHREAD_MUTEX_INITIALIZER;
static Conn *conns;

static int	sendfc(int, IxpFcall*, uchar*, uint);

/*
 * Every reply goes through here: a parked read runs on its own thread,
 * so two threads can be writing to the same connection at once. 9P
 * matches replies to requests by tag, and devmnt pipelines on one
 * connection, so interleaving is legal; the lock keeps the bytes of
 * one message together.
 */
static void
csend(Conn *c, IxpFcall *r, uchar *out, int max)
{
	pthread_mutex_lock(&c->wlock);
	sendfc(c->fd, r, out, max);
	pthread_mutex_unlock(&c->wlock);
}

static void
connref(Conn *c)
{
	pthread_mutex_lock(&connlock);
	c->nref++;
	pthread_mutex_unlock(&connlock);
}

static void
connunref(Conn *c)
{
	int dead;
	Conn **l;

	pthread_mutex_lock(&connlock);
	dead = --c->nref == 0 && c->closing;
	if(dead){
		for(l = &conns; *l != nil; l = &(*l)->next)
			if(*l == c){
				*l = c->next;
				break;
			}
	}
	pthread_mutex_unlock(&connlock);
	if(dead){
		close(c->fd);
		free(c);
	}
}

/*
 * Does any fid or parked read still name this node? Called under
 * domlock, so fids cannot change; parked lists have their own lock.
 */
static int
nodeheld(Node *n)
{
	Conn *c;
	Fid *f;
	Req *q;
	int i, j, held;

	held = 0;
	pthread_mutex_lock(&connlock);
	for(c = conns; c != nil && !held; c = c->next){
		for(i = 0; i < MAXFID; i++){
			f = &c->fids[i];
			if(!f->used)
				continue;
			if(f->val.node == n){
				held = 1;
				break;
			}
			if(f->val.kind == VCtx && f->val.set != nil)
				for(j = 0; j < f->val.nset; j++)
					if(f->val.set[j] == n){
						held = 1;
						break;
					}
		}
		if(held)
			break;
		pthread_mutex_lock(&c->rlock);
		for(q = c->parked; q != nil; q = q->next)
			if(q->n == n){
				held = 1;
				break;
			}
		pthread_mutex_unlock(&c->rlock);
	}
	pthread_mutex_unlock(&connlock);
	return held;
}

static void
notify(void)
{
	pthread_cond_broadcast(&domcv);
}

/* libixp's allocator pair */
void*
ixp_emalloc(uint n)
{
	return malloc(n);
}

void
ixp_efree(void *p)
{
	free(p);
}

void*
ixp_erealloc(void *p, uint n)
{
	return realloc(p, n);
}

/* ---------- wire ---------- */

static uint32_t
le32(uchar *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24);
}

static int
readfull(int fd, void *v, long n)
{
	char *p;
	long r;

	p = v;
	while(n > 0){
		r = read(fd, p, n);
		if(r <= 0)
			return r < 0 ? -1 : 0;
		p += r;
		n -= r;
	}
	return 1;
}

static int
writefull(int fd, const void *v, long n)
{
	const char *p;
	long r;

	p = v;
	while(n > 0){
		r = write(fd, p, n);
		if(r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

static int
recvfc(int fd, IxpFcall *fc, uchar *buf, uint max)
{
	uchar hdr[4];
	uint n;
	IxpMsg m;

	if(readfull(fd, hdr, 4) <= 0)
		return 0;
	n = le32(hdr);
	if(n < 7 || n > max)
		return -1;
	memmove(buf, hdr, 4);
	if(readfull(fd, buf + 4, n - 4) <= 0)
		return -1;
	m = ixp_message((char*)buf, n, MsgUnpack);
	if(ixp_msg2fcall(&m, fc) == 0)
		return -1;
	return 1;
}

static int
sendfc(int fd, IxpFcall *fc, uchar *buf, uint max)
{
	IxpMsg m;
	uint n;

	m = ixp_message((char*)buf, max, MsgPack);
	n = ixp_fcall2msg(&m, fc);
	if(n == 0 || writefull(fd, buf, n) < 0)
		return -1;
	return 0;
}

/* ---------- qids and stats ---------- */

static IxpQid
qidof(Val *v)
{
	IxpQid q;
	unsigned h;
	int i;

	memset(&q, 0, sizeof q);
	q.version = 0;
	if(v->kind == VNode){
		q.type = P9_QTDIR;
		q.path = v->node->uid;
		q.version = v->node->sgen;
	}else if(v->kind == VCtx){
		q.type = P9_QTDIR;
		h = 2166136261u;
		for(i = 0; i < v->nset; i++){
			h = (h ^ v->set[i]->uid) * 16777619u;
			if(v->set[i]->sgen > q.version)
				q.version = v->set[i]->sgen;
		}
		q.path = 0xC0000000u | (h & 0x3FFFFFFF);
	}else{
		q.type = P9_QTFILE;
		q.path = 0x80000000u | (v->node->uid << 4) | (v->kind & 0xF);
		q.version = v->kind == VSheet ? v->node->sgen : v->node->gen;
	}
	return q;
}

static int
filelen(Val *v)
{
	char buf[512];

	switch(v->kind){
	case VAttr: {
		char *s = node_attrval(v->node, v->attr);
		return s ? strlen(s) : 0;
	}
	case VText:
		return strlen(v->node->text);
	case VTag:
		return strlen(v->node->tag);
	case VUid:
		snprintf(buf, sizeof buf, "0x%x", v->node->uid);
		return strlen(buf);
	case VGen:
	case VWait:
		snprintf(buf, sizeof buf, "%u", v->node->sgen);
		return strlen(buf);
	case VStyle: {
		int n = css_format(v->node, buf, sizeof buf);
		return n < (int)sizeof buf ? n : (int)sizeof buf - 1;
	}
	case VSheet:
		return strlen(css_sheet(v->sheet));
	case VHtml:
	case VMove:
	case VNew:
		return 0;
	default:
		return 0;
	}
}

static void
statof(Val *v, const char *name, IxpStat *st)
{
	memset(st, 0, sizeof *st);
	st->qid = qidof(v);
	st->uid = "none";
	st->gid = "none";
	st->muid = "none";
	if(name){
		st->name = (char*)name;
	}else{
		static char nm[64];
		switch(v->kind){
		case VNode: snprintf(nm, sizeof nm, "%s", v->node->tag); break;
		case VCtx: snprintf(nm, sizeof nm, "ctx"); break;
		case VAttr: snprintf(nm, sizeof nm, "@%s", v->attr); break;
		case VText: snprintf(nm, sizeof nm, "text()"); break;
		case VTag: snprintf(nm, sizeof nm, ".tag"); break;
		case VUid: snprintf(nm, sizeof nm, ".uid"); break;
		case VGen: snprintf(nm, sizeof nm, ".gen"); break;
		case VWait: snprintf(nm, sizeof nm, ".wait"); break;
		case VSheet: snprintf(nm, sizeof nm, "%s", css_sheetname(v->sheet)); break;
		case VHtml: snprintf(nm, sizeof nm, ".html"); break;
		case VMove: snprintf(nm, sizeof nm, ".move"); break;
		case VNew: snprintf(nm, sizeof nm, ".new"); break;
		default: snprintf(nm, sizeof nm, ".event"); break;
		}
		st->name = nm;
	}
	if(v->kind == VNode || v->kind == VCtx){
		st->mode = P9_DMDIR|0555;
		st->length = 0;
	}else{
		st->mode = (v->kind == VEvent || v->kind == VHtml ||
		    v->kind == VMove || v->kind == VNew) ? 0222 :
		    (v->kind == VSheet && v->sheet != 0) ? 0666 : 0444;
		st->length = filelen(v);
	}
}

/* ---------- files ---------- */

static char*
filecontent(Val *v, char *buf, int nbuf, int *len)
{
	char *s;

	switch(v->kind){
	case VAttr:
		s = node_attrval(v->node, v->attr);
		if(s == nil)
			s = "";
		*len = strlen(s);
		return s;
	case VText:
		*len = strlen(v->node->text);
		return v->node->text;
	case VTag:
		*len = strlen(v->node->tag);
		return v->node->tag;
	case VUid:
		snprintf(buf, nbuf, "0x%x", v->node->uid);
		*len = strlen(buf);
		return buf;
	case VGen:
		snprintf(buf, nbuf, "%u", v->node->sgen);
		*len = strlen(buf);
		return buf;
	case VStyle:
		*len = css_format(v->node, buf, nbuf);
		if(*len >= nbuf)
			*len = nbuf - 1;
		return buf;
	case VSheet: {
		char *s = css_sheet(v->sheet);
		*len = strlen(s);
		return s;
	}
	default:
		*len = 0;
		return "";
	}
}

typedef struct Ent Ent;
struct Ent {
	char	name[64];
	Val	v;
};

static int
entries(Val *v, Ent *e, int max)
{
	int i, j, n, nth;
	char name[64];

	n = 0;
	if(v->kind == VCtx){
		for(i = 0; i < v->nset && n < max; i++){
			snprintf(e[n].name, sizeof e[n].name, "%08d", i);
			e[n].v.kind = VNode;
			e[n].v.node = v->set[i];
			n++;
		}
		return n;
	}
	if(v->kind != VNode)
		return 0;
	e[n].name[0] = 0;
	snprintf(e[n].name, sizeof e[n].name, ".uid"); e[n].v.kind = VUid; e[n].v.node = v->node; n++;
	snprintf(e[n].name, sizeof e[n].name, ".tag"); e[n].v.kind = VTag; e[n].v.node = v->node; n++;
	snprintf(e[n].name, sizeof e[n].name, ".gen"); e[n].v.kind = VGen; e[n].v.node = v->node; n++;
	snprintf(e[n].name, sizeof e[n].name, ".wait"); e[n].v.kind = VWait; e[n].v.node = v->node; n++;
	snprintf(e[n].name, sizeof e[n].name, ".style"); e[n].v.kind = VStyle; e[n].v.node = v->node; n++;
	snprintf(e[n].name, sizeof e[n].name, ".event"); e[n].v.kind = VEvent; e[n].v.node = v->node; n++;
	if(v->node->special == 0){
		snprintf(e[n].name, sizeof e[n].name, ".html"); e[n].v.kind = VHtml; e[n].v.node = v->node; n++;
		snprintf(e[n].name, sizeof e[n].name, ".move"); e[n].v.kind = VMove; e[n].v.node = v->node; n++;
		snprintf(e[n].name, sizeof e[n].name, ".new"); e[n].v.kind = VNew; e[n].v.node = v->node; n++;
	}
	snprintf(e[n].name, sizeof e[n].name, "text()"); e[n].v.kind = VText; e[n].v.node = v->node; n++;
	for(i = 0; i < v->node->nattr && n < max; i++){
		snprintf(e[n].name, sizeof e[n].name, "@%s", v->node->attr[i].name);
		e[n].v.kind = VAttr;
		e[n].v.node = v->node;
		e[n].v.attr = v->node->attr[i].name;
		n++;
	}
	if(v->node->special == SStyle){
		for(i = 0; i < 3 && n < max; i++){
			snprintf(e[n].name, sizeof e[n].name, "%s", css_sheetname(i));
			e[n].v.kind = VSheet;
			e[n].v.node = v->node;
			e[n].v.sheet = i;
			n++;
		}
	}
	for(i = 0; i < v->node->nkid && n < max; i++){
		nth = 0;
		for(j = 0; j < i; j++)
			if(strcmp(v->node->kid[j]->tag, v->node->kid[i]->tag) == 0)
				nth++;
		if(nth == 0)
			snprintf(name, sizeof name, "%s", v->node->kid[i]->tag);
		else
			snprintf(name, sizeof name, "%s[%d]", v->node->kid[i]->tag, nth + 1);
		snprintf(e[n].name, sizeof e[n].name, "%s", name);
		e[n].v.kind = VNode;
		e[n].v.node = v->node->kid[i];
		n++;
	}
	return n;
}

static long
dirread(Val *v, uchar *buf, long n, uint64_t off)
{
	Ent e[128];
	uchar all[MAXMSG];
	IxpMsg m;
	IxpStat st;
	char *last;
	int i, ne;
	long total, k;

	ne = entries(v, e, 128);
	m = ixp_message((char*)all, sizeof all, MsgPack);
	for(i = 0; i < ne; i++){
		last = m.pos;
		statof(&e[i].v, e[i].name, &st);
		ixp_pstat(&m, &st);
		if(m.pos > m.end){
			m.pos = last;
			break;
		}
	}
	total = m.pos - m.data;
	if(off >= (uint64_t)total)
		return 0;
	k = total - off;
	if(k > n)
		k = n;
	memmove(buf, all + off, k);
	return k;
}

static int
stale(Val *v)
{
	if(v->kind == VNode || v->kind == VAttr || v->kind == VText ||
	   v->kind == VTag || v->kind == VUid || v->kind == VGen ||
	   v->kind == VWait || v->kind == VEvent || v->kind == VStyle ||
	   v->kind == VSheet || v->kind == VHtml || v->kind == VMove ||
	   v->kind == VNew)
		return v->node != nil && v->node->removed;
	return 0;
}

/* ---------- fids ---------- */

static Fid*
findfid(Conn *c, unsigned fid)
{
	int i;

	for(i = 0; i < MAXFID; i++)
		if(c->fids[i].used && c->fids[i].fid == fid)
			return &c->fids[i];
	return nil;
}

static Fid*
newfid(Conn *c, unsigned fid)
{
	int i;

	if(findfid(c, fid) != nil)
		return nil;
	for(i = 0; i < MAXFID; i++)
		if(!c->fids[i].used){
			memset(&c->fids[i], 0, sizeof c->fids[i]);
			c->fids[i].fid = fid;
			c->fids[i].used = 1;
			return &c->fids[i];
		}
	return nil;
}

static void
dropfid(Fid *f)
{
	val_free(&f->val);
	memset(f, 0, sizeof *f);
	f->used = 0;
}

/* ---------- dispatch ---------- */

static void
err(Conn *c, uint16_t tag, const char *s, uchar *out)
{
	IxpFcall r;

	memset(&r, 0, sizeof r);
	r.hdr.type = P9_RError;
	r.hdr.tag = tag;
	r.error.ename = (char*)s;
	csend(c, &r, out, MAXMSG);
}

static void
dispatch_locked(Conn *c, IxpFcall *fc, uchar *in, uchar *out)
{
	Fid *f, *nf;
	Val cur, nx;
	IxpFcall r;
	IxpStat st;
	IxpMsg sm;
	uchar sb[MAXMSG];
	char errbuf[256], buf[512];
	char *data;
	int i, nq, len;
	long k;
	uint32_t nfid;

	USED(in);
	memset(&r, 0, sizeof r);
	r.hdr.tag = fc->hdr.tag;
	switch(fc->hdr.type){
	case P9_TVersion:
		r.hdr.type = P9_RVersion;
		r.rversion.msize = fc->tversion.msize > MAXMSG ? MAXMSG : fc->tversion.msize;
		r.rversion.version = "9P2000";
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TAuth:
		err(c, fc->hdr.tag, "authentication not required", out);
		return;

	case P9_TAttach:
		f = newfid(c, fc->hdr.fid);
		if(f == nil){
			err(c, fc->hdr.tag, "fid in use", out);
			return;
		}
		f->val.kind = VNode;
		f->val.node = domroot;
		r.hdr.type = P9_RAttach;
		r.rattach.qid = qidof(&f->val);
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TFlush:
		flushreq(c, fc->tflush.oldtag);
		r.hdr.type = P9_RFlush;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TWalk:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			err(c, fc->hdr.tag, "unknown fid", out);
			return;
		}
		nfid = fc->twalk.newfid;
		if(nfid != fc->hdr.fid && findfid(c, nfid) != nil){
			err(c, fc->hdr.tag, "fid in use", out);
			return;
		}
		val_copy(&cur, &f->val);
		nq = 0;
		for(i = 0; i < fc->twalk.nwname; i++){
			errbuf[0] = 0;
			if(val_step(&cur, fc->twalk.wname[i], &nx, errbuf, sizeof errbuf) < 0){
				if(nq == 0){
					val_free(&cur);
					err(c, fc->hdr.tag, errbuf, out);
					return;
				}
				break;
			}
			val_free(&cur);
			cur = nx;
			r.rwalk.wqid[nq++] = qidof(&cur);
			if(nq >= 16)
				break;
		}
		if(nq == fc->twalk.nwname){
			if(nfid == fc->hdr.fid){
				val_free(&f->val);
				f->val = cur;
			}else{
				nf = newfid(c, nfid);
				if(nf == nil){
					val_free(&cur);
					err(c, fc->hdr.tag, "no free fids", out);
					return;
				}
				nf->val = cur;
			}
		}else
			val_free(&cur);
		r.hdr.type = P9_RWalk;
		r.rwalk.nwqid = nq;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TOpen:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			err(c, fc->hdr.tag, "unknown fid", out);
			return;
		}
		f->open = 1;
		r.hdr.type = P9_ROpen;
		r.ropen.qid = qidof(&f->val);
		r.ropen.iounit = MAXMSG - 24;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TRead:
		f = findfid(c, fc->hdr.fid);
		if(f == nil || !f->open){
			err(c, fc->hdr.tag, "fid not open", out);
			return;
		}
		if(stale(&f->val)){
			err(c, fc->hdr.tag, "stale", out);
			return;
		}
		if(f->val.kind == VNode || f->val.kind == VCtx){
			k = dirread(&f->val, sb, fc->tread.count, fc->tread.offset);
			r.hdr.type = P9_RRead;
			r.rread.count = k;
			r.rread.data = (char*)sb;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(f->val.kind == VEvent){
			err(c, fc->hdr.tag, "write-only", out);
			return;
		}
		data = filecontent(&f->val, buf, sizeof buf, &len);
		if(fc->tread.offset >= (uint64_t)len){
			r.hdr.type = P9_RRead;
			r.rread.count = 0;
			r.rread.data = "";
			csend(c, &r, out, MAXMSG);
			return;
		}
		k = len - fc->tread.offset;
		if(k > fc->tread.count)
			k = fc->tread.count;
		r.hdr.type = P9_RRead;
		r.rread.count = k;
		r.rread.data = data + fc->tread.offset;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TWrite:
		f = findfid(c, fc->hdr.fid);
		if(f == nil || !f->open){
			err(c, fc->hdr.tag, "fid not open", out);
			return;
		}
		if(f->val.kind == VHtml){
			char *s, ebuf[256];

			s = malloc(fc->twrite.count + 1);
			if(s == nil){
				err(c, fc->hdr.tag, "out of memory", out);
				return;
			}
			memmove(s, fc->twrite.data, fc->twrite.count);
			s[fc->twrite.count] = 0;
			dom_clear_children(f->val.node);
			free(f->val.node->text);
			f->val.node->text = strdup("");
			if(dom_parse_fragment(s, f->val.node, ebuf, sizeof ebuf) < 0){
				free(s);
				err(c, fc->hdr.tag, ebuf, out);
				return;
			}
			free(s);
			dom_touch(f->val.node);
			dom_restyle();
			dom_reclaim(nodeheld);
			r.hdr.type = P9_RWrite;
			r.rwrite.count = fc->twrite.count;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(f->val.kind == VNew){
			char *s, *e;
			Node *n = f->val.node;
			Node *kid;
			int i, ok;

			s = malloc(fc->twrite.count + 1);
			if(s == nil){
				err(c, fc->hdr.tag, "out of memory", out);
				return;
			}
			memmove(s, fc->twrite.data, fc->twrite.count);
			s[fc->twrite.count] = 0;
			e = s + strlen(s);
			while(e > s && (e[-1] == '\n' || e[-1] == '\r'))
				*--e = 0;
			ok = s[0] != 0 && strcmp(s, "style") != 0 &&
			    strcmp(s, "text()") != 0;
			for(i = 0; ok && s[i] != 0; i++)
				if(!isalnum((uchar)s[i]) && s[i] != '-' &&
				    s[i] != '_' && s[i] != ':' && s[i] != '.')
					ok = 0;
			if(!ok || n->nkid >= (int)nelem(n->kid)){
				free(s);
				err(c, fc->hdr.tag, "bad element name", out);
				return;
			}
			kid = node_mk(s, "", n);
			if(kid == nil){
				dom_reclaim(nodeheld);
				kid = node_mk(s, "", n);
			}
			free(s);
			if(kid == nil){
				err(c, fc->hdr.tag, "out of nodes", out);
				return;
			}
			if(verbose)
				fprintf(stderr, "new element %s under uid=0x%x\n",
				    kid->tag, n->uid);
			dom_touch(kid);
			dom_restyle();
			r.hdr.type = P9_RWrite;
			r.rwrite.count = fc->twrite.count;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(f->val.kind == VMove){
			char *s, ebuf[256];
			Val dst;

			s = malloc(fc->twrite.count + 1);
			if(s == nil){
				err(c, fc->hdr.tag, "out of memory", out);
				return;
			}
			memmove(s, fc->twrite.data, fc->twrite.count);
			s[fc->twrite.count] = 0;
			{
				char *e = s + strlen(s);
				while(e > s && (e[-1] == '\n' || e[-1] == '\r'))
					*--e = 0;
			}
			if(dom_resolve(s, &dst, ebuf, sizeof ebuf) < 0){
				free(s);
				err(c, fc->hdr.tag, ebuf, out);
				return;
			}
			if(dst.kind != VNode || dom_move(f->val.node, dst.node) < 0){
				free(s);
				val_free(&dst);
				err(c, fc->hdr.tag, "cannot move there", out);
				return;
			}
			val_free(&dst);
			free(s);
			r.hdr.type = P9_RWrite;
			r.rwrite.count = fc->twrite.count;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(f->val.kind == VSheet){
			char *s, *e;

			if(f->val.sheet == 0){
				err(c, fc->hdr.tag, "read-only", out);
				return;
			}
			s = malloc(fc->twrite.count + 1);
			if(s == nil){
				err(c, fc->hdr.tag, "out of memory", out);
				return;
			}
			memmove(s, fc->twrite.data, fc->twrite.count);
			s[fc->twrite.count] = 0;
			e = s + strlen(s);
			while(e > s && (e[-1] == '\n' || e[-1] == '\r'))
				*--e = 0;
			css_set_sheet(f->val.sheet, s);
			dom_touch(f->val.node);
			free(s);
		}else if(f->val.kind == VText || f->val.kind == VAttr){
			char *s, *e;

			s = malloc(fc->twrite.count + 1);
			if(s == nil){
				err(c, fc->hdr.tag, "out of memory", out);
				return;
			}
			memmove(s, fc->twrite.data, fc->twrite.count);
			s[fc->twrite.count] = 0;
			e = s + strlen(s);
			while(e > s && (e[-1] == '\n' || e[-1] == '\r'))
				*--e = 0;
			if(f->val.kind == VText){
				dom_settext(f->val.node, s);
				dom_restyle();
			}else
				dom_setattr(f->val.node, f->val.attr, s);
			free(s);
		}else{
			err(c, fc->hdr.tag, "read-only", out);
			return;
		}
		r.hdr.type = P9_RWrite;
		r.rwrite.count = fc->twrite.count;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TStat:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			err(c, fc->hdr.tag, "unknown fid", out);
			return;
		}
		if(stale(&f->val)){
			err(c, fc->hdr.tag, "stale", out);
			return;
		}
		statof(&f->val, nil, &st);
		sm = ixp_message((char*)sb, sizeof sb, MsgPack);
		ixp_pstat(&sm, &st);
		r.hdr.type = P9_RStat;
		r.rstat.nstat = sm.pos - sm.data;
		r.rstat.stat = (uint8_t*)sb;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TCreate: {
		Fid *f = findfid(c, fc->hdr.fid);
		Node *n;
		char *name;
		int i;

		if(f == nil || f->val.kind != VNode){
			err(c, fc->hdr.tag, "not a directory", out);
			return;
		}
		name = fc->tcreate.name;
		if(name == nil || name[0] == 0){
			err(c, fc->hdr.tag, "empty name", out);
			return;
		}
		n = f->val.node;
		if(name[0] != '@'){
			/*
			 * An element: a child node with this tag, appended in
			 * document order. The fid becomes the new node, as 9P
			 * create says it does.
			 */
			Node *kid;

			for(i = 0; name[i] != 0; i++)
				if(!isalnum((uchar)name[i]) && name[i] != '-' &&
				    name[i] != '_' && name[i] != ':' && name[i] != '.'){
					err(c, fc->hdr.tag, "bad element name", out);
					return;
				}
			if(strcmp(name, "style") == 0 || strcmp(name, "text()") == 0){
				err(c, fc->hdr.tag, "reserved name", out);
				return;
			}
			if(n->nkid >= (int)nelem(n->kid)){
				err(c, fc->hdr.tag, "too many children", out);
				return;
			}
			if(verbose)
				fprintf(stderr, "create element %s under uid=0x%x\n",
				    name, n->uid);
			kid = node_mk(name, "", n);
			if(kid == nil){
				dom_reclaim(nodeheld);
				kid = node_mk(name, "", n);
			}
			if(kid == nil){
				err(c, fc->hdr.tag, "out of nodes", out);
				return;
			}
			dom_touch(kid);
			dom_restyle();
			f->val.node = kid;
			f->open = 1;
			r.hdr.type = P9_RCreate;
			r.rcreate.qid = qidof(&f->val);
			r.rcreate.iounit = MAXMSG - 24;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(node_attrval(n, name + 1) != nil){
			err(c, fc->hdr.tag, "file exists", out);
			return;
		}
		node_attr(n, name + 1, "");
		f->val.kind = VAttr;
		f->val.attr = nil;
		for(i = 0; i < n->nattr; i++)
			if(strcmp(n->attr[i].name, name + 1) == 0)
				f->val.attr = n->attr[i].name;
		f->open = 1;
		r.hdr.type = P9_RCreate;
		r.rcreate.qid = qidof(&f->val);
		r.rcreate.iounit = MAXMSG - 24;
		dom_restyle();
		csend(c, &r, out, MAXMSG);
		return;
	}

	case P9_TRemove:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			err(c, fc->hdr.tag, "unknown fid", out);
			return;
		}
		if(stale(&f->val)){
			err(c, fc->hdr.tag, "stale", out);
			return;
		}
		if(f->val.kind == VAttr){
			dom_rmattr(f->val.node, f->val.attr);
			dropfid(f);
			r.hdr.type = P9_RRemove;
			csend(c, &r, out, MAXMSG);
			return;
		}
		if(f->val.kind != VNode || f->val.node->parent == nil){
			err(c, fc->hdr.tag, "can only remove an element or attribute", out);
			return;
		}
		dom_remove(f->val.node);
		dropfid(f);
		dom_reclaim(nodeheld);
		r.hdr.type = P9_RRemove;
		csend(c, &r, out, MAXMSG);
		return;

	case P9_TClunk:
		f = findfid(c, fc->hdr.fid);
		if(f != nil)
			dropfid(f);
		r.hdr.type = P9_RClunk;
		csend(c, &r, out, MAXMSG);
		return;

	default:
		err(c, fc->hdr.tag, "unsupported", out);
		return;
	}
}

static Evq*
evqget(Node *n)
{
	Evq *e;

	pthread_mutex_lock(&evqlock);
	e = n->evq;
	if(e == nil){
		e = calloc(1, sizeof *e);
		pthread_mutex_init(&e->mu, nil);
		pthread_cond_init(&e->cv, nil);
		n->evq = e;
	}
	pthread_mutex_unlock(&evqlock);
	return e;
}

/*
 * TFlush: take the request out of the parked list and wake its thread.
 * The one that unlinks wins; if it was already answered, this finds
 * nothing and the flush is a no-op, which the client tolerates.
 *
 * Called with domlock held (the VWait waiter's mutex); for an event it
 * takes the queue mutex, which is the waiter's.
 */
static void
flushreq(Conn *c, uint16_t oldtag)
{
	Req *q, **l;
	Node *n;
	int kind;

	if(verbose)
		fprintf(stderr, "flush: oldtag=%u\n", oldtag);
	pthread_mutex_lock(&c->rlock);
	for(l = &c->parked; (q = *l) != nil; l = &q->next)
		if(q->tag == oldtag){
			if(verbose)
				fprintf(stderr, "flush: cancel tag=%u uid=0x%x\n",
				    q->tag, q->n->uid);
			*l = q->next;
			n = q->n;
			kind = q->kind;
			if(kind == VWait){
				q->cancelled = 1;
				pthread_cond_broadcast(&domcv);
			}else{
				Evq *e = evqget(n);

				pthread_mutex_lock(&e->mu);
				q->cancelled = 1;
				pthread_cond_broadcast(&e->cv);
				pthread_mutex_unlock(&e->mu);
			}
			break;
		}
	pthread_mutex_unlock(&c->rlock);
}

/*
 * Unlink a request from the parked list. Returns 0 if a flush already
 * took it: the reply must not be sent then.
 */
static int
unpark(Req *q)
{
	Req **l, *x;
	int found;

	found = 0;
	pthread_mutex_lock(&q->c->rlock);
	for(l = &q->c->parked; (x = *l) != nil; l = &x->next)
		if(x == q){
			*l = q->next;
			found = 1;
			break;
		}
	pthread_mutex_unlock(&q->c->rlock);
	return found;
}

static int
evqpush(Req *q)
{
	Evq *e;
	Ev *v;
	int len;
	void *p;

	e = evqget(q->n);
	len = q->count;
	p = q->data != nil ? (void*)q->data : "";
	v = malloc(sizeof *v);
	v->s = malloc(len + 1);
	memmove(v->s, p, len);
	v->s[len] = 0;
	v->n = len;
	pthread_mutex_lock(&e->mu);
	while(e->n == (int)nelem(e->q) && !q->cancelled)
		pthread_cond_wait(&e->cv, &e->mu);
	if(q->cancelled){
		pthread_mutex_unlock(&e->mu);
		free(v->s);
		free(v);
		return -1;
	}
	e->q[e->t] = v;
	e->t = (e->t + 1) % nelem(e->q);
	e->n++;
	pthread_cond_broadcast(&e->cv);
	pthread_mutex_unlock(&e->mu);
	return 0;
}

static int
evqpop(Req *q, void *p, int max)
{
	Evq *e;
	Ev *v;
	int k;

	e = evqget(q->n);
	pthread_mutex_lock(&e->mu);
	while(e->n == 0 && !q->cancelled)
		pthread_cond_wait(&e->cv, &e->mu);
	if(q->cancelled || e->n == 0){
		pthread_mutex_unlock(&e->mu);
		return -1;
	}
	v = e->q[e->h];
	e->h = (e->h + 1) % nelem(e->q);
	e->n--;
	pthread_cond_broadcast(&e->cv);
	pthread_mutex_unlock(&e->mu);
	k = v->n < max ? v->n : max;
	memmove(p, v->s, k);
	free(v->s);
	free(v);
	return k;
}

/*
 * A read of `.event` or `.wait` has no answer until something happens.
 * Answering it on the connection's thread would stop every other request
 * on that conversation, so the request is handed to its own thread and
 * the reply is sent later with the request's tag.  The client may keep
 * using the same mount: devmnt has several requests in flight anyway.
 */
/* store the new stamp only if the fid still names the same node */
static void
setgenlast(Conn *c, unsigned fid, Node *n, unsigned g)
{
	Fid *f;

	f = findfid(c, fid);
	if(f != nil && f->used && f->val.node == n)
		f->genlast = g;
}

static void
waitreply(Req *q)
{
	char buf[32];
	IxpFcall r;
	uchar out[MAXMSG+4];
	unsigned g;
	int n;

	memset(&r, 0, sizeof r);
	r.hdr.type = P9_RRead;
	r.hdr.tag = q->tag;
	/* offset 0: the current stamp; past it: end of file, so cat stops */
	if(q->count == 0 || q->offset > 0){
		if(!unpark(q))
			return;
		r.rread.count = 0;
		r.rread.data = "";
		csend(q->c, &r, out, MAXMSG);
		return;
	}
	/*
	 * The first read on a fid returns at once. Later reads at offset 0
	 * wait for the next touch, then return the new stamp; the reader
	 * seeks back to 0 and reads again.
	 */
	pthread_mutex_lock(&domlock);
	while((g = q->n->sgen) == q->genlast && !q->n->removed &&
	    !q->cancelled)
		pthread_cond_wait(&domcv, &domlock);
	pthread_mutex_unlock(&domlock);
	if(!unpark(q))
		return;
	setgenlast(q->c, q->fid, q->n, g);
	n = snprintf(buf, sizeof buf, "%u", g);
	if(n > q->count)
		n = q->count;
	r.rread.count = n;
	r.rread.data = buf;
	csend(q->c, &r, out, MAXMSG);
}

static void
eventreply(Req *q)
{
	IxpFcall r;
	uchar out[MAXMSG+4];
	char buf[MAXMSG];
	int n, max;

	memset(&r, 0, sizeof r);
	if(!q->write){
		max = q->count > (int)sizeof buf ? (int)sizeof buf : q->count;
		if(verbose)
			fprintf(stderr, "eventread: wait uid=0x%x\n", q->n->uid);
		n = evqpop(q, buf, max);
		if(n < 0)
			return;
		if(verbose)
			fprintf(stderr, "eventread: got %d\n", n);
		if(!unpark(q))
			return;
		r.hdr.type = P9_RRead;
		r.hdr.tag = q->tag;
		r.rread.count = n;
		r.rread.data = buf;
	}else{
		if(verbose)
			fprintf(stderr, "event uid=0x%x %.*s\n", q->n->uid,
			    q->count,
			    q->data ? (char*)q->data : "");
		if(verbose)
			fprintf(stderr, "eventwrite: push uid=0x%x\n", q->n->uid);
		if(evqpush(q) < 0)
			return;
		if(!unpark(q))
			return;
		r.hdr.type = P9_RWrite;
		r.hdr.tag = q->tag;
		r.rwrite.count = q->count;
	}
	csend(q->c, &r, out, MAXMSG);
}

static void*
reqthread(void *v)
{
	Req *q;

	q = v;
	if(q->kind == VWait)
		waitreply(q);
	else
		eventreply(q);
	unpark(q);	/* no-op if the reply already did it */
	free(q->data);
	connunref(q->c);
	free(q);
	return nil;
}

/*
 * Hand a parked request to a thread. Returns -1 if it could not be set
 * up, so the caller can fall back to answering it in place.
 */
static int
defer(Conn *c, Fid *f, IxpFcall *fc)
{
	Req *q;
	pthread_t th;

	q = calloc(1, sizeof *q);
	if(q == nil)
		return -1;
	q->c = c;
	q->n = f->val.node;
	q->tag = fc->hdr.tag;
	q->fid = fc->hdr.fid;
	q->kind = f->val.kind;
	q->genlast = f->genlast;
	if(f->val.kind == VWait){
		q->offset = fc->tread.offset;
		q->count = fc->tread.count;
	}else if(fc->hdr.type == P9_TRead){
		q->count = fc->tread.count;
	}else{
		q->write = 1;
		q->count = fc->twrite.count;
		if(q->count > 0){
			q->data = malloc(q->count);
			if(q->data == nil){
				free(q);
				return -1;
			}
			memmove(q->data, fc->twrite.data, q->count);
		}
	}
	if(verbose)
		fprintf(stderr, "park: tag=%u kind=%d uid=0x%x\n",
		    q->tag, q->kind, q->n->uid);
	pthread_mutex_lock(&c->rlock);
	q->next = c->parked;
	c->parked = q;
	pthread_mutex_unlock(&c->rlock);
	connref(c);
	if(pthread_create(&th, nil, reqthread, q) != 0){
		unpark(q);
		connunref(c);
		free(q->data);
		free(q);
		return -1;
	}
	pthread_detach(th);
	return 0;
}

static void
dispatch(Conn *c, IxpFcall *fc, uchar *in, uchar *out)
{
	Fid *f;

	if(fc->hdr.type == P9_TRead || fc->hdr.type == P9_TWrite){
		f = findfid(c, fc->hdr.fid);
		if(f != nil && (f->val.kind == VWait || f->val.kind == VEvent)){
			if(!f->open){
				err(c, fc->hdr.tag, "fid not open", out);
				return;
			}
			/* a VWait is read-only; a VEvent reads and writes */
			if(f->val.kind == VEvent || fc->hdr.type == P9_TRead){
				if(defer(c, f, fc) == 0)
					return;
				err(c, fc->hdr.tag, "cannot park request", out);
				return;
			}
		}
	}
	pthread_mutex_lock(&domlock);
	dispatch_locked(c, fc, in, out);
	pthread_mutex_unlock(&domlock);
}


static void*
serve(void *arg)
{
	Conn *c;
	IxpFcall fc;
	uchar in[MAXMSG+4], out[MAXMSG+4];
	int r;

	c = arg;
	for(;;){
		memset(&fc, 0, sizeof fc);
		r = recvfc(c->fd, &fc, in, sizeof in);
		if(r <= 0)
			break;
		dispatch(c, &fc, in, out);
		ixp_freefcall(&fc);
	}
	pthread_mutex_lock(&connlock);
	c->closing = 1;
	pthread_mutex_unlock(&connlock);
	connunref(c);
	return nil;
}

int
main(int argc, char **argv)
{
	struct sockaddr_in a;
	int lfd, cfd, port, one;
	pthread_t th;
	Conn *c;
	char *page, ebuf[256];
	int i;

	port = 5642;
	verbose = 0;
	page = nil;
	i = 1;
	if(argc > 1 && isdigit((uchar)argv[1][0])){
		port = atoi(argv[1]);
		i = 2;
	}
	for(; i < argc; i++){
		if(strcmp(argv[i], "-v") == 0)
			verbose = 1;
		else
			page = argv[i];
	}
	domnotify = notify;
	dom_init();
	if(page != nil){
		if(dom_load_file(page, ebuf, sizeof ebuf) < 0)
			fprintf(stderr, "domserve: %s\n", ebuf);
		else{
			char spath[1024], buf[8192], *slash;
			FILE *f;
			size_t n;

			slash = strrchr(page, '/');
			if(slash != nil)
				snprintf(spath, sizeof spath, "%.*s/site.css",
				    (int)(slash - page), page);
			else
				snprintf(spath, sizeof spath, "site.css");
			f = fopen(spath, "r");
			if(f != nil){
				n = fread(buf, 1, sizeof buf - 1, f);
				fclose(f);
				buf[n] = 0;
				css_set_sheet(1, buf);
			}
		}
	}

	lfd = socket(AF_INET, SOCK_STREAM, 0);
	if(lfd < 0){
		perror("socket");
		return 1;
	}
	one = 1;
	setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
	memset(&a, 0, sizeof a);
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sin_port = htons(port);
	if(bind(lfd, (struct sockaddr*)&a, sizeof a) < 0){
		perror("bind");
		return 1;
	}
	listen(lfd, 8);
	signal(SIGPIPE, SIG_IGN);
	fprintf(stderr, "domserve: tcp!*!%d\n", port);
	for(;;){
		cfd = accept(lfd, nil, nil);
		if(cfd < 0){
			if(errno == EINTR)
				continue;
			perror("accept");
			break;
		}
		c = calloc(1, sizeof *c);
		if(c == nil){
			close(cfd);
			continue;
		}
		c->fd = cfd;
		c->nref = 1;
		pthread_mutex_init(&c->wlock, nil);
		pthread_mutex_init(&c->rlock, nil);
		pthread_mutex_lock(&connlock);
		c->next = conns;
		conns = c;
		pthread_mutex_unlock(&connlock);
		if(pthread_create(&th, nil, serve, c) != 0){
			close(cfd);
			free(c);
			continue;
		}
		pthread_detach(th);
	}
	return 0;
}
