/*
 * Backplane 9P server.  One reader per connection, one pending table per
 * connection, no handler ever blocks.  A Tread on an event file parks the
 * tag; a Twrite on the matching click file completes it.  Replies can go
 * out of order, which is what the client tag mux expects.
 */
#include <string.h>
#include "p9.h"


#ifdef P9_WASM
static uchar arena[131072];
static uint arena_used;

void*
ixp_emalloc(uint n)
{
	void *p;

	n = (n + 7) & ~7;
	if(arena_used + n > sizeof arena)
		return nil;
	p = arena + arena_used;
	arena_used += n;
	return p;
}

/* libixp's pair, not libc's: the arena is reset per message. */
void
ixp_efree(void *p)
{
	USED(p);
}

void
p9_arena_reset(void)
{
	arena_used = 0;
}
#else
#include <stdlib.h>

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

void
p9_arena_reset(void)
{
}
#endif

static uint32_t
le32(uchar *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24);
}

static int
readfull(P9Chan *c, void *buf, long n)
{
	long r;
	uchar *p;

	p = buf;
	while(n > 0){
		r = c->read(c, p, n);
		if(r <= 0)
			return r < 0 ? -1 : 0;
		p += r;
		n -= r;
	}
	return 1;
}

static int
writefull(P9Chan *c, const void *buf, long n)
{
	long r;
	const uchar *p;

	p = buf;
	while(n > 0){
		r = c->write(c, p, n);
		if(r <= 0)
			return -1;
		p += r;
		n -= r;
	}
	return 0;
}

int
p9_recv(P9Chan *c, IxpFcall *fc, uchar *buf, uint max)
{
	uchar hdr[4];
	uint n;
	IxpMsg m;

	if(readfull(c, hdr, 4) <= 0)
		return 0;
	n = le32(hdr);
	if(n < 7 || n > max)
		return -1;
	memcpy(buf, hdr, 4);
	if(readfull(c, buf + 4, n - 4) <= 0)
		return -1;
	m = ixp_message((char*)buf, n, MsgUnpack);
	if(ixp_msg2fcall(&m, fc) == 0)
		return -1;
	return 1;
}

int
p9_send(P9Chan *c, IxpFcall *fc, uchar *buf, uint max)
{
	IxpMsg m;
	uint n;

	m = ixp_message((char*)buf, max, MsgPack);
	n = ixp_fcall2msg(&m, fc);
	if(n == 0 || writefull(c, buf, n) < 0){
		return -1;
	}
	return 0;
}

static P9Fid*
findfid(P9Conn *c, uint32_t fid)
{
	int i;

	for(i = 0; i < P9_MAXFID; i++)
		if(c->fids[i].node != nil && c->fids[i].fid == fid)
			return &c->fids[i];
	return nil;
}

static P9Fid*
newfid(P9Conn *c, uint32_t fid, P9Node *n)
{
	int i;

	for(i = 0; i < P9_MAXFID; i++)
		if(c->fids[i].node == nil){
			c->fids[i].fid = fid;
			c->fids[i].node = n;
			c->fids[i].open = 0;
			c->fids[i].mode = 0;
			return &c->fids[i];
		}
	return nil;
}

static P9Node*
child(P9Node *n, const char *name)
{
	P9Node *k;
	int i;

	if(n == nil || (n->mode & P9_DMDIR) == 0)
		return nil;
	if(strcmp(name, "..") == 0)
		return n->parent != nil ? n->parent : n;
	if(strcmp(name, ".") == 0)
		return n;
	for(i = 0; i < n->nkids; i++){
		k = n->kids[i];
		if(strcmp(k->name, name) == 0)
			return k;
	}
	return nil;
}

static IxpQid
qidof(P9Node *n)
{
	IxpQid q;

	q.type = (n->mode & P9_DMDIR) ? P9_QTDIR : P9_QTFILE;
	q.version = 0;
	q.path = n->qid;
	return q;
}

static void
reply(P9Conn *c, IxpFcall *fc)
{
	p9_send(c->chan, fc, c->out, sizeof c->out);
}

static void
error(P9Conn *c, uint16_t tag, const char *s)
{
	IxpFcall r;

	memset(&r, 0, sizeof r);
	r.hdr.type = P9_RError;
	r.hdr.tag = tag;
	r.error.ename = (char*)s;
	reply(c, &r);
}

static void
replyread(P9Conn *c, uint16_t tag, const char *data, long n)
{
	IxpFcall r;

	memset(&r, 0, sizeof r);
	r.hdr.type = P9_RRead;
	r.hdr.tag = tag;
	r.rread.count = n;
	r.rread.data = (char*)data;
	reply(c, &r);
}

static void
complete(P9Conn *c, P9Pending *p, const char *data, long n)
{
	if(!p->used)
		return;
	if(n > (long)p->count)
		n = p->count;
	replyread(c, p->tag, data, n);
	p->used = 0;
}

/* Complete the first pending read of /site/<site>/button. */
int
p9_wake(P9Server *s, uint32_t site)
{
	P9Conn *c;
	P9Node *n;
	int i, j;
	P9Fid *f;

	if(site >= P9_MAXCONN)
		return 0;
	for(i = 0; i < s->nconn; i++){
		c = s->conns[i];
		if(c == nil)
			continue;
		for(j = 0; j < P9_MAXPEND; j++){
			if(!c->pend[j].used)
				continue;
			f = findfid(c, c->pend[j].fid);
			if(f == nil)
				continue;
			n = f->node;
			if(n->kind == P9KBUTTON && (uint32_t)(uintptr_t)n->aux == site){
				complete(c, &c->pend[j], "click\n", 6);
				return 1;
			}
		}
	}
	return 0;
}

static int
pendread(P9Conn *c, uint16_t tag, uint32_t fid, uint64_t off, uint32_t count)
{
	int i;

	for(i = 0; i < P9_MAXPEND; i++)
		if(!c->pend[i].used){
			c->pend[i].used = 1;
			c->pend[i].flushed = 0;
			c->pend[i].tag = tag;
			c->pend[i].fid = fid;
			c->pend[i].off = off;
			c->pend[i].count = count;
			return 0;
		}
	return -1;
}

static void
statnode(P9Node *n, IxpStat *st)
{
	memset(st, 0, sizeof *st);
	st->qid = qidof(n);
	st->mode = n->mode;
	st->name = (char*)n->name;
	st->uid = "none";
	st->gid = "none";
	st->muid = "none";
	st->atime = st->mtime = 0;
	st->length = n->length;
}

/*
 * Directory reads are a packed stream of stat entries; the offset is
 * the byte offset into that stream.
 */
static long
readdirnode(P9Conn *c, P9Node *n, uchar *buf, long len, uint64_t off)
{
	uchar all[P9_MAXMSG];
	IxpMsg m;
	IxpStat st;
	long total, k;
	int i;

	USED(c);
	m = ixp_message((char*)all, sizeof all, MsgPack);
	for(i = 0; i < n->nkids; i++){
		statnode(n->kids[i], &st);
		ixp_pstat(&m, &st);
		if(m.pos > m.end)
			return -1;
	}
	total = m.pos - m.data;
	if(off >= total)
		return 0;
	k = total - off;
	if(k > len)
		k = len;
	memmove(buf, all+off, k);
	return k;
}

static int
dispatch(P9Conn *c, IxpFcall *fc)
{
	P9Server *s;
	P9Fid *f;
	P9Node *n;
	IxpFcall r;
	IxpQid q;
	IxpStat st;
	uchar stbuf[256];
	IxpMsg sm;
	char *name;
	uint32_t nfid, cnt;
	int i, nq, site;
	long len;

	s = c->srv;
	memset(&r, 0, sizeof r);
	r.hdr.tag = fc->hdr.tag;

	switch(fc->hdr.type){
	case P9_TVersion:
		c->msize = fc->tversion.msize;
		if(c->msize > P9_MAXMSG)
			c->msize = P9_MAXMSG;
		r.hdr.type = P9_RVersion;
		r.rversion.msize = c->msize;
		r.rversion.version = (char*)IXP_VERSION;
		reply(c, &r);
		return 0;

	case P9_TAttach:
		f = newfid(c, fc->hdr.fid, s->root);
		if(f == nil){
			error(c, fc->hdr.tag, "no fids");
			return 0;
		}
		r.hdr.type = P9_RAttach;
		r.rattach.qid = qidof(s->root);
		reply(c, &r);
		return 0;

	case P9_TWalk:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			error(c, fc->hdr.tag, "unknown fid");
			return 0;
		}
		nfid = fc->twalk.newfid;
		if(nfid != fc->hdr.fid && findfid(c, nfid) != nil){
			error(c, fc->hdr.tag, "fid in use");
			return 0;
		}
		n = f->node;
		nq = 0;
		for(i = 0; i < fc->twalk.nwname; i++){
			name = fc->twalk.wname[i];
			n = child(n, name);
			if(n == nil)
				break;
			q = qidof(n);
			r.rwalk.wqid[nq++] = q;
		}
		if(nq == fc->twalk.nwname){
			if(nfid == fc->hdr.fid)
				f->node = n;
			else if(newfid(c, nfid, n) == nil){
				error(c, fc->hdr.tag, "no fids");
				return 0;
			}
		}
		r.hdr.type = P9_RWalk;
		r.rwalk.nwqid = nq;
		reply(c, &r);
		return 0;

	case P9_TOpen:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			error(c, fc->hdr.tag, "unknown fid");
			return 0;
		}
		f->open = 1;
		f->mode = fc->topen.mode;
		r.hdr.type = P9_ROpen;
		r.ropen.qid = qidof(f->node);
		r.ropen.iounit = c->msize > 24 ? c->msize - 24 : 0;
		reply(c, &r);
		return 0;

	case P9_TRead:
		f = findfid(c, fc->hdr.fid);
		if(f == nil || !f->open){
			error(c, fc->hdr.tag, "fid not open");
			return 0;
		}
		n = f->node;
		if(n->kind == P9KBUTTON){
			site = (uint32_t)(uintptr_t)n->aux;
			if(site < P9_MAXCONN && s->clicks[site] > 0){
				s->clicks[site]--;
				replyread(c, fc->hdr.tag, "click\n",
				    fc->tread.count < 6 ? fc->tread.count : 6);
			}else if(pendread(c, fc->hdr.tag, fc->hdr.fid,
			    fc->tread.offset, fc->tread.count) < 0)
				error(c, fc->hdr.tag, "too many pending reads");
			return 0;
		}
		if(n->kind == P9KDIR){
			cnt = fc->tread.count;
			if(cnt > sizeof c->data)
				cnt = sizeof c->data;
			len = readdirnode(c, n, c->data, cnt, fc->tread.offset);
			if(len < 0)
				error(c, fc->hdr.tag, "readdir");
			else{
				r.hdr.type = P9_RRead;
				r.rread.count = len;
				r.rread.data = (char*)c->data;
				reply(c, &r);
			}
			return 0;
		}
		if(n->kind == P9KFILE && n->read != nil){
			cnt = fc->tread.count;
			if(cnt > sizeof c->data)
				cnt = sizeof c->data;
			len = n->read(c, n, c->data, cnt, fc->tread.offset);
			if(len < 0)
				error(c, fc->hdr.tag, "read error");
			else{
				r.hdr.type = P9_RRead;
				r.rread.count = len;
				r.rread.data = (char*)c->data;
				reply(c, &r);
			}
			return 0;
		}
		error(c, fc->hdr.tag, "not a file");
		return 0;

	case P9_TWrite:
		f = findfid(c, fc->hdr.fid);
		if(f == nil || !f->open){
			error(c, fc->hdr.tag, "fid not open");
			return 0;
		}
		n = f->node;
		if(n->kind == P9KBUTTON){
			site = (uint32_t)(uintptr_t)n->aux;
			if(site < P9_MAXCONN && p9_wake(s, site) == 0)
				s->clicks[site]++;
			if(p9_clickhook != nil)
				p9_clickhook(site);
		}else if(n->kind == P9KFILE && n->write != nil)
			n->write(c, n, (uchar*)fc->twrite.data,
			    fc->twrite.count, fc->twrite.offset);
		else{
			error(c, fc->hdr.tag, "not writable");
			return 0;
		}
		r.hdr.type = P9_RWrite;
		r.rwrite.count = fc->twrite.count;
		reply(c, &r);
		return 0;

	case P9_TClunk:
		f = findfid(c, fc->hdr.fid);
		if(f != nil){
			f->node = nil;
			f->open = 0;
		}
		r.hdr.type = P9_RClunk;
		reply(c, &r);
		return 0;

	case P9_TStat:
		f = findfid(c, fc->hdr.fid);
		if(f == nil){
			error(c, fc->hdr.tag, "unknown fid");
			return 0;
		}
		statnode(f->node, &st);
		sm = ixp_message((char*)stbuf, sizeof stbuf, MsgPack);
		ixp_pstat(&sm, &st);
		r.hdr.type = P9_RStat;
		r.rstat.nstat = sm.pos - sm.data;
		r.rstat.stat = stbuf;
		reply(c, &r);
		return 0;

	case P9_TFlush:
		for(i = 0; i < P9_MAXPEND; i++)
			if(c->pend[i].used && c->pend[i].tag == fc->tflush.oldtag){
				c->pend[i].used = 0;
				c->pend[i].flushed = 1;
			}
		r.hdr.type = P9_RFlush;
		reply(c, &r);
		return 0;

	case P9_TCreate:
	case P9_TRemove:
	case P9_TWStat:
	default:
		error(c, fc->hdr.tag, "unsupported");
		return 0;
	}
}

void
p9_server_init(P9Server *s)
{
	int i;

	memset(s, 0, sizeof *s);
	extern void p9_tree_init(P9Node**);
	p9_tree_init(&s->root);
	for(i = 0; i < P9_MAXCONN; i++)
		s->clicks[i] = 0;
}

void (*p9_clickhook)(uint32_t site);

int
p9_addconn(P9Server *s, P9Conn *c, P9Chan *ch, uint32_t who)
{
	if(s->nconn >= P9_MAXCONN)
		return -1;
	memset(c, 0, sizeof *c);
	c->chan = ch;
	c->srv = s;
	c->who = who;
	c->msize = P9_MAXMSG;
	s->conns[s->nconn++] = c;
	return 0;
}

int
p9_serve(P9Conn *c)
{
	IxpFcall fc;
	int r;

	r = p9_recv(c->chan, &fc, c->in, sizeof c->in);
	if(r <= 0)
		return r;
	dispatch(c, &fc);
	ixp_freefcall(&fc);
	p9_arena_reset();
	return 1;
}
