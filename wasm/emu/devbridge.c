/*
 * #D - the canvas device and the kernel-side UI.
 *
 * The JavaScript side is boot firmware: it owns a canvas and a raw
 * event pipe, nothing else.  This device owns the framebuffer, the
 * layout, the widgets and the hit-testing.  It serves the outer
 * namespace:
 *
 *	/draw/screen		RGBA pixels, read-only
 *	/draw/kbd		queued key runes, read-only
 *	/draw/count/text	the count widget's text, read/write
 *	/draw/inc/event		blocking clicks on the button, read-only
 *
 * The outer layer mounts /draw/count and /draw/inc onto the applet's
 * empty /ui/count and /ui/inc.  The applet's own #D root does not show
 * /draw at all, so the widget tree is reachable only through the binds.
 */
#ifdef WASM_NET
#include "export.h"
#endif
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "draw.h"

enum
{
	Qroot,
	Qdraw,
	Qscreen,
	Qkbd,
	Qcount,
	Qcounttext,
	Qinc,
	Qincevent,
	Qui,
	Quicount,
	Quiinc,
	Qdev,
	Qcons,
	Qboot,
	Qmod = 64,
};

typedef struct Embedded Embedded;
struct Embedded
{
	char	*name;
	uchar	*data;
	int	len;
};

extern Embedded	embedded[];
extern int	nembedded;
extern Pgrp	*wasm_outerpgrp;
extern void	host_console(void*, long);
extern int	host_event_read(void*);

static Qid	rootqid = { Qroot, 0, QTDIR };
static int	mouseprev;
static int	keyq[32];
static int	kbdh, kbdt;

static int
modindex(ulong q)
{
	int i;

	i = q - Qmod;
	if(i < 0 || i >= nembedded)
		return -1;
	return i;
}

static int
isdirqid(ulong q)
{
	return q == Qroot || q == Qdraw || q == Qcount || q == Qinc ||
		q == Qui || q == Quicount || q == Quiinc || q == Qdev ||
		q == Qboot;
}

static int
outeronly(ulong q)
{
	return q == Qdraw || q == Qscreen || q == Qkbd || q == Qcount ||
		q == Qcounttext || q == Qinc || q == Qincevent;
}

static int
isouter(void)
{
	return up->env->pgrp == wasm_outerpgrp;
}

static char*
qname(ulong q, ulong *len, ulong *perm)
{
	*len = 0;
	*perm = 0444;
	switch(q){
	case Qroot:	*perm = DMDIR|0555; return "/";
	case Qdraw:	*perm = DMDIR|0555; return "draw";
	case Qscreen:	*len = draw_screensize(); return "screen";
	case Qkbd:	return "kbd";
	case Qcount:	*perm = DMDIR|0555; return "count";
	case Qcounttext: *perm = 0666; *len = strlen(draw_text()); return "text";
	case Qinc:	*perm = DMDIR|0555; return "inc";
	case Qincevent:	return "event";
	case Qui:	*perm = DMDIR|0555; return "ui";
	case Quicount:	*perm = DMDIR|0555; return "count";
	case Quiinc:	*perm = DMDIR|0555; return "inc";
	case Qdev:	*perm = DMDIR|0555; return "dev";
	case Qcons:	*perm = 0222; return "cons";
	case Qboot:	*perm = DMDIR|0555; return "boot";
	default:
		if(modindex(q) >= 0){
			*len = embedded[modindex(q)].len;
			return embedded[modindex(q)].name;
		}
		return nil;
	}
}

static ulong
parentof(ulong q)
{
	switch(q){
	case Qscreen:
	case Qkbd:
	case Qcount:
	case Qinc:
		return Qdraw;
	case Qcounttext:
		return Qcount;
	case Qincevent:
		return Qinc;
	case Qdraw:
	case Qui:
	case Qdev:
	case Qboot:
		return Qroot;
	case Quicount:
	case Quiinc:
		return Qui;
	case Qcons:
		return Qdev;
	}
	return Qroot;
}

static ulong
childof(ulong q, char *name)
{
	int i;

	if(q == Qroot){
		if(strcmp(name, "ui") == 0)
			return Qui;
		if(strcmp(name, "dev") == 0)
			return Qdev;
		if(strcmp(name, "boot") == 0)
			return Qboot;
		if(strcmp(name, "draw") == 0 && isouter())
			return Qdraw;
	} else if(q == Qdraw && isouter()){
		if(strcmp(name, "screen") == 0)
			return Qscreen;
		if(strcmp(name, "kbd") == 0)
			return Qkbd;
		if(strcmp(name, "count") == 0)
			return Qcount;
		if(strcmp(name, "inc") == 0)
			return Qinc;
	} else if(q == Qcount){
		if(strcmp(name, "text") == 0)
			return Qcounttext;
	} else if(q == Qinc){
		if(strcmp(name, "event") == 0)
			return Qincevent;
	} else if(q == Qui){
		if(strcmp(name, "count") == 0)
			return Quicount;
		if(strcmp(name, "inc") == 0)
			return Quiinc;
	} else if(q == Qdev){
		if(strcmp(name, "cons") == 0)
			return Qcons;
	} else if(q == Qboot){
		for(i = 0; i < nembedded; i++)
			if(strcmp(name, embedded[i].name) == 0)
				return Qmod + i;
	}
	return (ulong)-1;
}

static void
setqid(Chan *c, ulong q)
{
	c->qid.path = q;
	c->qid.vers = 0;
	c->qid.type = isdirqid(q) ? QTDIR : QTFILE;
}

static Chan*
dattach(char *spec)
{
	Chan *c;

	if(!emptystr(spec) && strcmp(spec, "*") != 0)
		error(Ebadspec);
	c = devattach('D', spec);
	c->qid = rootqid;
	return c;
}

static Walkqid*
dwalk(Chan *c, Chan *nc, char **name, int nname)
{
	Walkqid *wq;
	ulong q, nq;
	int j, found, alloc;

	if(nname > 0)
		isdir(c);
	alloc = 0;
	wq = smalloc(sizeof(Walkqid)+(nname > 1 ? nname-1 : 0)*sizeof(Qid));
	if(nc == nil){
		nc = devclone(c);
		nc->type = 0;
		alloc = 1;
	}
	wq->clone = nc;
	q = c->qid.path;
	for(j = 0; j < nname; j++){
		if(!(nc->qid.type & QTDIR)){
			if(j == 0)
				error(Enotdir);
			break;
		}
		if(strcmp(name[j], ".") == 0){
			setqid(nc, q);
			wq->qid[wq->nqid++] = nc->qid;
			continue;
		}
		if(strcmp(name[j], "..") == 0){
			nq = parentof(q);
			if(outeronly(nq) && !isouter())
				nq = q;
			q = nq;
			setqid(nc, q);
			wq->qid[wq->nqid++] = nc->qid;
			continue;
		}
		found = 0;
		nq = childof(q, name[j]);
		if(nq != (ulong)-1){
			q = nq;
			found = 1;
		}
		if(!found){
			if(j == 0)
				error(Enonexist);
			strncpy(up->env->errstr, Enonexist, ERRMAX);
			break;
		}
		setqid(nc, q);
		wq->qid[wq->nqid++] = nc->qid;
	}
	if(wq->nqid < nname){
		if(alloc){
			wq->clone->aux = nil;
			wq->clone->type = 0;
			cclose(wq->clone);
		}
		wq->clone = nil;
	} else
		setqid(nc, q);
	return wq;
}

static int
dstat(Chan *c, uchar *dp, int n)
{
	Dir d;
	char *name;
	ulong len, perm;

	name = qname(c->qid.path, &len, &perm);
	if(name == nil)
		error(Enonexist);
	devdir(c, c->qid, name, len, eve, perm, &d);
	return convD2M(&d, dp, n);
}

static Chan*
dopen(Chan *c, int mode)
{
	if(c->qid.type & QTDIR){
		c->mode = openmode(mode);
		c->flag |= COPEN;
		c->offset = 0;
		return c;
	}
	if(mode & (ORCLOSE|OTRUNC))
		error(Eperm);
	c->mode = openmode(mode);
	c->flag |= COPEN;
	c->offset = 0;
	c->iounit = 0;
	return c;
}

static void
dclose(Chan *c)
{
	USED(c);
}

static int
dgen(Chan *c, char *name, Dirtab *tab, int ntab, int s, Dir *dp)
{
	static char *drawkids[] = { "screen", "kbd", "count", "inc" };
	static ulong drawq[] = { Qscreen, Qkbd, Qcount, Qinc };
	char **kids;
	ulong *qs, q, len, perm;
	int n;

	USED(tab); USED(ntab);
	if(name != nil)
		return -1;
	q = c->qid.path;
	if(s == DEVDOTDOT){
		q = parentof(q);
		qname(q, &len, &perm);
		devdir(c, (Qid){q, 0, isdirqid(q) ? QTDIR : QTFILE},
			qname(q, &len, &perm), len, eve, perm, dp);
		return 1;
	}
	switch(q){
	case Qroot:
		if(isouter()){
			if(s == 0){ devdir(c, (Qid){Qdraw,0,QTDIR}, "draw", 0, eve, DMDIR|0555, dp); return 1; }
			s--;
		}
		if(s == 0){ devdir(c, (Qid){Qui,0,QTDIR}, "ui", 0, eve, DMDIR|0555, dp); return 1; }
		if(s == 1){ devdir(c, (Qid){Qdev,0,QTDIR}, "dev", 0, eve, DMDIR|0555, dp); return 1; }
		if(s == 2){ devdir(c, (Qid){Qboot,0,QTDIR}, "boot", 0, eve, DMDIR|0555, dp); return 1; }
		return -1;
	case Qdraw:
		if(!isouter() || s >= nelem(drawkids))
			return -1;
		q = drawq[s];
		qname(q, &len, &perm);
		devdir(c, (Qid){q,0,isdirqid(q) ? QTDIR : QTFILE},
			drawkids[s], len, eve, perm, dp);
		return 1;
	case Qcount:
		if(s >= 1)
			return -1;
		devdir(c, (Qid){Qcounttext,0,QTFILE}, "text",
			strlen(draw_text()), eve, 0666, dp);
		return 1;
	case Qinc:
		if(s >= 1)
			return -1;
		devdir(c, (Qid){Qincevent,0,QTFILE}, "event", 0, eve, 0444, dp);
		return 1;
	case Qui:
		if(s >= 2)
			return -1;
		kids = (char*[]){ "count", "inc" };
		qs = (ulong[]){ Quicount, Quiinc };
		devdir(c, (Qid){qs[s],0,QTDIR}, kids[s], 0, eve, DMDIR|0555, dp);
		return 1;
	case Qdev:
		if(s >= 1)
			return -1;
		devdir(c, (Qid){Qcons,0,QTFILE}, "cons", 0, eve, 0222, dp);
		return 1;
	case Qboot:
		if(s >= nembedded)
			return -1;
		devdir(c, (Qid){Qmod+s,0,QTFILE}, embedded[s].name,
			embedded[s].len, eve, 0444, dp);
		return 1;
	}
	return -1;
}

static void
kbdpush(int r)
{
	int n;

	n = (kbdt + 1) % nelem(keyq);
	if(n == kbdh)
		return;
	keyq[kbdt] = r;
	kbdt = n;
}

static int
kbdget(void)
{
	int r;

	if(kbdh == kbdt)
		return -1;
	r = keyq[kbdh];
	kbdh = (kbdh + 1) % nelem(keyq);
	return r;
}

/*
 * Block on the firmware's raw event pipe until a completed click is
 * inside the drawn button.  Mouse moves and keys are consumed here,
 * not by JavaScript, so all UI semantics stay in the kernel.
 */
static void
uiwait(void)
{
	int ev[4], armed, x, y, b;

	armed = 0;
	for(;;){
#ifdef WASM_NET
		if(p9_net_takeclick()){
			draw_press(0);
			return;
		}
#endif
		if(host_event_read(ev) <= 0)
			continue;
		if(ev[0] == 0){
			x = ev[1];
			y = ev[2];
			b = ev[3];
			if((b&1) && !(mouseprev&1) && draw_hit(x, y)){
				armed = 1;
				draw_press(1);
			}
			if(!(b&1) && (mouseprev&1)){
				draw_press(0);
				if(armed && draw_hit(x, y)){
					armed = 0;
					mouseprev = b;
#ifdef WASM_NET
					p9_net_click();
#endif
					return;
				}
				armed = 0;
			}
			mouseprev = b;
		} else if(ev[0] == 1 && ev[2] != 0)
			kbdpush(ev[1]);
	}
}

static long
dread(Chan *c, void *va, long n, vlong off)
{
	Embedded *e;
	int i, r;
	long m;
	char buf[UTFmax];

	if(c->qid.type & QTDIR)
		return devdirread(c, va, n, nil, 0, dgen);
	switch(c->qid.path){
	case Qcons:
		return 0;
	case Qincevent:
		uiwait();
		if(n > 6)
			n = 6;
		memmove(va, "click\n", n);
		return n;
	case Qcounttext:
		m = strlen(draw_text());
		if(off < 0 || off >= m)
			return 0;
		m -= off;
		if(m > n)
			m = n;
		memmove(va, draw_text()+off, m);
		return m;
	case Qscreen:
		m = draw_screensize();
		if(off < 0 || off >= m)
			return 0;
		m -= off;
		if(m > n)
			m = n;
		memmove(va, draw_screen()+off, m);
		return m;
	case Qkbd:
		r = kbdget();
		if(r < 0)
			return 0;
		i = runetochar(buf, (Rune*)&r);
		if(i > n)
			i = n;
		memmove(va, buf, i);
		return i;
	}
	i = modindex(c->qid.path);
	if(i < 0)
		error(Enonexist);
	e = &embedded[i];
	if(off < 0 || off >= e->len)
		return 0;
	m = e->len - off;
	if(m > n)
		m = n;
	memmove(va, e->data + off, m);
	return m;
}

static long
dwrite(Chan *c, void *va, long n, vlong off)
{
	char buf[32];

	USED(off);
	switch(c->qid.path){
	case Qcons:
		host_console(va, n);
		return n;
	case Qcounttext:
		if(n >= sizeof buf)
			n = sizeof buf - 1;
		memmove(buf, va, n);
		buf[n] = 0;
		draw_set_count(buf);
		return n;
	}
	error(Eperm);
	return 0;
}

static void
dremove(Chan *c)
{
	USED(c);
	error(Eperm);
}

static int
dwstat(Chan *c, uchar *dp, int n)
{
	USED(c); USED(dp); USED(n);
	error(Eperm);
	return 0;
}

Dev bridgedevtab = {
	'D',
	"canvas",

	devinit,
	dattach,
	dwalk,
	dstat,
	dopen,
	devcreate,
	dclose,
	dread,
	devbread,
	dwrite,
	devbwrite,
	dremove,
	dwstat,
};
