/*
 * #D - the browser bridge device.
 *
 * This is the wasm runner's replacement for #U (devharvey.c).  It has
 * two jobs:
 *
 *   - a small static tree the runner owns: /boot/<module>.dis (the
 *     embedded Dis modules), /dev/cons (the console), and the empty
 *     directories /dom, /ui, /ui/count and /ui/inc that the outer
 *     namespace uses as mount points;
 *
 *   - /transport, a byte-stream file.  Writing a 9P T-message to it
 *     hands the bytes to the JavaScript /dom server; reading returns
 *     the R-message.  devmnt mounts that channel, so the DOM tree the
 *     browser serves is an ordinary 9P mount in the runner's
 *     namespace, and the applet reaches it only through the mounts the
 *     outer layer placed in the applet's namespace.
 *
 * No host file system is visible: there is no walk from #D to the
 * browser's DOM except the mounted transport, and the applet's #D
 * instance has no /dom mount at all.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"

enum
{
	Qroot,
	Qdom,
	Qboot,
	Qui,
	Qcount,
	Qinc,
	Qdev,
	Qcons,
	Qtransport,
	Qmod = 64,		/* modules are Qmod + index */
	Qmax = 128,
};

typedef struct Embedded Embedded;
struct Embedded
{
	char	*name;		/* file name under /boot */
	uchar	*data;
	int	len;
};

extern Embedded	embedded[];	/* generated from util/wasm/modules */
extern int	nembedded;

extern	long	host_9p_read(void*, long);
extern	long	host_9p_write(void*, long);
extern	void	host_console(void*, long);
extern	void	host_9p_reset(void);
extern	Pgrp	*wasm_outerpgrp;

static char	Errmsg[ERRMAX];
static Qid	rootqid = { Qroot, 0, QTDIR };

static int
modindex(ulong qid)
{
	int i;

	i = qid - Qmod;
	if(i < 0 || i >= nembedded)
		return -1;
	return i;
}

static int
isdirqid(ulong q)
{
	return q == Qroot || q == Qdom || q == Qboot || q == Qui ||
		q == Qcount || q == Qinc || q == Qdev;
}

static char*
qname(ulong q, ulong *len, ulong *perm)
{
	*len = 0;
	*perm = 0444;
	switch(q){
	case Qroot:	*perm = DMDIR|0555; return "/";
	case Qdom:	*perm = DMDIR|0555; return "dom";
	case Qboot:	*perm = DMDIR|0555; return "boot";
	case Qui:	*perm = DMDIR|0555; return "ui";
	case Qcount:	*perm = DMDIR|0555; return "count";
	case Qinc:	*perm = DMDIR|0555; return "inc";
	case Qdev:	*perm = DMDIR|0555; return "dev";
	case Qcons:	*perm = 0222; return "cons";
	case Qtransport: *perm = 0666; return "transport";
	default:
		if(modindex(q) >= 0){
			*len = embedded[modindex(q)].len;
			return embedded[modindex(q)].name;
		}
		return nil;
	}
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
	ulong q;
	int i, j, found, alloc;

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
			switch(q){
			case Qdom: case Qboot: case Qui: case Qdev:
			case Qcount: case Qinc: case Qcons:
				q = Qroot;
				break;
			}
			setqid(nc, q);
			wq->qid[wq->nqid++] = nc->qid;
			continue;
		}
		found = 0;
		if(q == Qroot){
			if(strcmp(name[j], "dom") == 0){ q = Qdom; found = 1; }
			else if(strcmp(name[j], "boot") == 0){ q = Qboot; found = 1; }
			else if(strcmp(name[j], "ui") == 0){ q = Qui; found = 1; }
			else if(strcmp(name[j], "dev") == 0){ q = Qdev; found = 1; }
			else if(strcmp(name[j], "transport") == 0 &&
				up->env->pgrp == wasm_outerpgrp){
				q = Qtransport;
				found = 1;
			}
		} else if(q == Qboot){
			for(i = 0; i < nembedded; i++)
				if(strcmp(name[j], embedded[i].name) == 0){
					q = Qmod + i;
					found = 1;
					break;
				}
		} else if(q == Qui){
			if(strcmp(name[j], "count") == 0){ q = Qcount; found = 1; }
			else if(strcmp(name[j], "inc") == 0){ q = Qinc; found = 1; }
		} else if(q == Qdev){
			if(strcmp(name[j], "cons") == 0){ q = Qcons; found = 1; }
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
	if(c->qid.path == Qtransport && up->env->pgrp != wasm_outerpgrp)
		error(Eperm);	/* the applet's namespace has no route to /dom */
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
	if(c->qid.path == Qtransport)
		host_9p_reset();
}

static int
dgen(Chan *c, char *name, Dirtab *tab, int ntab, int s, Dir *dp)
{
	static char *rootkids[] = { "dom", "boot", "ui", "dev", "transport" };
	static ulong rootq[] = { Qdom, Qboot, Qui, Qdev, Qtransport };
	static char *uikids[] = { "count", "inc" };
	static ulong uiq[] = { Qcount, Qinc };
	char **kids;
	ulong *qs, q, len, perm;
	int i, n;

	USED(tab); USED(ntab);
	q = c->qid.path;
	if(s == DEVDOTDOT){
		q = Qroot;
		devdir(c, (Qid){q, 0, QTDIR}, "/", 0, eve, DMDIR|0555, dp);
		return 1;
	}
	if(name != nil){
		/* a lookup for stat/walk fallback */
		return -1;
	}
	if(q == Qroot){
		kids = rootkids;
		qs = rootq;
		n = nelem(rootkids);
	} else if(q == Qboot){
		if(s >= nembedded)
			return -1;
		devdir(c, (Qid){Qmod+s, 0, QTFILE}, embedded[s].name,
			embedded[s].len, eve, 0444, dp);
		return 1;
	} else if(q == Qui){
		kids = uikids;
		qs = uiq;
		n = nelem(uikids);
	} else if(q == Qdev){
		if(s >= 1)
			return -1;
		devdir(c, (Qid){Qcons, 0, QTFILE}, "cons", 0, eve, 0222, dp);
		return 1;
	} else
		return -1;
	if(s >= n)
		return -1;
	for(i = 0; i < s; i++)
		;
	q = qs[s];
	qname(q, &len, &perm);
	devdir(c, (Qid){q, 0, isdirqid(q) ? QTDIR : QTFILE}, kids[s],
		len, eve, perm, dp);
	return 1;
}

static long
dread(Chan *c, void *va, long n, vlong off)
{
	Embedded *e;
	int i;
	long m;

	if(c->qid.type & QTDIR)
		return devdirread(c, va, n, nil, 0, dgen);
	switch(c->qid.path){
	case Qcons:
		return 0;
	case Qtransport:
		m = host_9p_read(va, n);
		if(m < 0)
			error(Eio);
		return m;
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
	USED(off);
	switch(c->qid.path){
	case Qcons:
		host_console(va, n);
		return n;
	case Qtransport:
		if(host_9p_write(va, n) != n)
			error(Eio);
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
	"browser",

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
