/*
 * #D for a whole application: a small file tree the page fills before the
 * program starts, and the few devices a drawn program opens.
 *
 *	/dis, /data, ...	files the page put there (disvm_file)
 *	/dev/draw/new		reads "id 0 0 0 0 0 width height"
 *	/dev/draw/0/data	draw9 messages, executed as they are written
 *	/dev/draw/0/scene	scene text, handed to the page as written
 *	/dev/mouse		input lines; a read waits for one
 *	/dev/cons /dev/null /dev/random
 *
 * A file the page marked as kept, and any file a program creates, may be
 * written; each write is handed to the page, which keeps what it wants.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "draw9.h"


enum
{
	Kdir,
	Kfile,
	Kcons,
	Knull,
	Krandom,
	Knew,
	Kdata,
	Kscene,
	Kmouse,

	Inmax	= 64*1024,
};

typedef struct Node Node;
struct Node
{
	char	*name;
	int	kind;
	ulong	perm;
	ulong	path;
	uchar	*data;
	ulong	len;
	ulong	cap;
	Node	*dotdot;
	Node	*down;
	Node	*next;
	Node	*all;		/* every node, newest first */
};

extern void	host_console(void*, long);
extern void	host_random(void*, long);
extern int	host_kept(char*, uchar*, long);
extern void	host_draw(uchar*, int, int, int*);
extern void	host_scene(uchar*, long);

static Node	*root;
static Node	*nodes;
static ulong	npath;
static char	inq[Inmax];
static int	inlen;
int		app_width = 640;
int		app_height = 480;

static Node*
mknode(Node *dd, char *name, int kind, ulong perm)
{
	Node *n, **l;

	n = malloc(sizeof *n);
	if(n == nil)
		return nil;
	memset(n, 0, sizeof *n);
	n->name = strdup(name);
	if(n->name == nil){
		free(n);
		return nil;
	}
	n->kind = kind;
	n->perm = perm;
	n->path = npath++;
	n->dotdot = dd != nil ? dd : n;
	n->all = nodes;
	nodes = n;
	if(dd != nil){
		for(l = &dd->down; *l != nil; l = &(*l)->next)
			;
		*l = n;
	}
	return n;
}

static Node*
child(Node *d, char *name)
{
	Node *n;

	for(n = d->down; n != nil; n = n->next)
		if(strcmp(n->name, name) == 0)
			return n;
	return nil;
}

static Node*
nodeof(Chan *c)
{
	Node *n;

	for(n = nodes; n != nil; n = n->all)
		if(n->path == c->qid.path)
			return n;
	error(Enonexist);
	return nil;
}

/* the node at a slash-separated path, its directories made as needed */
static Node*
mkpath(char *path, int kind, ulong perm)
{
	char elem[64];
	Node *d, *n;
	int i;

	d = root;
	for(;;){
		while(*path == '/')
			path++;
		for(i = 0; *path != 0 && *path != '/'; path++){
			if(i >= sizeof elem - 1)
				return nil;
			elem[i++] = *path;
		}
		elem[i] = 0;
		if(i == 0)
			return d;
		while(*path == '/')
			path++;
		n = child(d, elem);
		if(n == nil){
			if(*path != 0)
				n = mknode(d, elem, Kdir, DMDIR|0777);
			else
				n = mknode(d, elem, kind, perm);
		}
		if(n == nil)
			return nil;
		d = n;
	}
}

static int
setsize(Node *n, ulong len)
{
	uchar *p;
	ulong cap;

	if(len > n->cap){
		cap = n->cap != 0 ? n->cap : 1024;
		while(cap < len)
			cap *= 2;
		p = malloc(cap);
		if(p == nil)
			return -1;
		memmove(p, n->data, n->len);
		if(n->data != nil)
			free(n->data);
		n->data = p;
		n->cap = cap;
	}
	if(len > n->len)
		memset(n->data + n->len, 0, len - n->len);
	n->len = len;
	return 0;
}

int
app_tree(void)
{
	if(root != nil)
		return 0;
	root = mknode(nil, "/", Kdir, DMDIR|0777);
	if(root == nil)
		return -1;
	mkpath("/dev/cons", Kcons, 0666);
	mkpath("/dev/null", Knull, 0666);
	mkpath("/dev/random", Krandom, 0444);
	mkpath("/dev/mouse", Kmouse, 0444);
	mkpath("/dev/draw/new", Knew, 0444);
	mkpath("/dev/draw/0/data", Kdata, 0222);
	if(mkpath("/dev/draw/0/scene", Kscene, 0222) == nil)
		return -1;
	return 0;
}

int
app_file(char *path, uchar *data, int len, int writable)
{
	Node *n;

	n = mkpath(path, Kfile, writable ? 0666 : 0444);
	if(n == nil || n->kind != Kfile || setsize(n, len) < 0)
		return -1;
	memmove(n->data, data, len);
	return 0;
}

/* the path of a node, for the page */
static char*
pathof(Node *n, char *buf, int nbuf)
{
	char *p;
	int l;

	p = buf + nbuf - 1;
	*p = 0;
	for(; n->dotdot != n; n = n->dotdot){
		l = strlen(n->name);
		if(p - buf < l + 1)
			break;
		p -= l;
		memmove(p, n->name, l);
		*--p = '/';
	}
	return p;
}

/* queue an input line; -1 when it cannot be held */
int
app_input(char *s, int n)
{
	if(n < 0 || inlen + n > Inmax)
		return -1;
	memmove(inq + inlen, s, n);
	inlen += n;
	return 0;
}

/* would a read of this descriptor have to wait? */
int
app_mustwait(Chan *c)
{
	Node *n;

	if(c == nil || (c->qid.type & QTDIR) || root == nil)
		return 0;
	for(n = nodes; n != nil; n = n->all)
		if(n->path == c->qid.path)
			return n->kind == Kmouse && inlen == 0;
	return 0;
}

int
app_inputready(void)
{
	return inlen > 0;
}

/* one input line, or as much of it as fits */
int
app_takeinput(uchar *v, int n)
{
	int i;

	for(i = 0; i < n && i < inlen; i++){
		v[i] = inq[i];
		if(inq[i] == '\n'){
			i++;
			break;
		}
	}
	inlen -= i;
	memmove(inq, inq + i, inlen);
	return i;
}

static void
setqid(Chan *c, Node *n)
{
	c->qid.path = n->path;
	c->qid.vers = 0;
	c->qid.type = n->kind == Kdir ? QTDIR : QTFILE;
}

static Chan*
aattach(char *spec)
{
	Chan *c;

	if(app_tree() < 0)
		error(Enomem);
	c = devattach('D', spec);
	setqid(c, root);
	return c;
}

static Walkqid*
awalk(Chan *c, Chan *nc, char **name, int nname)
{
	Walkqid *wq;
	Node *n, *m;
	int j, alloc;

	n = nodeof(c);
	if(nname > 0 && n->kind != Kdir){
		kstrcpy(up->env->errstr, Enotdir, ERRMAX);
		return nil;
	}
	alloc = 0;
	wq = smalloc(sizeof(Walkqid)+(nname > 1 ? nname-1 : 0)*sizeof(Qid));
	if(nc == nil){
		nc = devclone(c);
		nc->type = 0;
		alloc = 1;
	}
	wq->clone = nc;
	for(j = 0; j < nname; j++){
		if(n->kind != Kdir){
			kstrcpy(up->env->errstr, Enotdir, ERRMAX);
			break;
		}
		if(strcmp(name[j], ".") == 0)
			m = n;
		else if(strcmp(name[j], "..") == 0)
			m = n->dotdot;
		else
			m = child(n, name[j]);
		if(m == nil){
			if(j == 0){
				if(alloc)
					cclose(nc);
				free(wq);
				kstrcpy(up->env->errstr, Enonexist, ERRMAX);
				return nil;
			}
			kstrcpy(up->env->errstr, Enonexist, ERRMAX);
			break;
		}
		n = m;
		setqid(nc, n);
		wq->qid[wq->nqid++] = nc->qid;
	}
	if(wq->nqid < nname){
		if(alloc)
			cclose(wq->clone);
		wq->clone = nil;
	}
	return wq;
}

static void
dirof(Chan *c, Node *n, Dir *dp)
{
	Qid q;

	q.path = n->path;
	q.vers = 0;
	q.type = n->kind == Kdir ? QTDIR : QTFILE;
	devdir(c, q, n->name, n->len, eve, n->perm, dp);
}

static int
astat(Chan *c, uchar *dp, int n)
{
	Dir d;

	dirof(c, nodeof(c), &d);
	return convD2M(&d, dp, n);
}

static Chan*
aopen(Chan *c, int mode)
{
	Node *n;
	int m;

	n = nodeof(c);
	m = openmode(mode);
	if(n->kind == Kdir){
		if(m != OREAD)
			error(Eperm);
	}else{
		if(m != OWRITE && !(n->perm & 0444))
			error(Eperm);
		if(m != OREAD && !(n->perm & 0222))
			error(Eperm);
		if((mode & OTRUNC) && n->kind == Kfile)
			n->len = 0;
	}
	c->mode = m;
	c->flag |= COPEN;
	c->offset = 0;
	return c;
}

static void
acreate(Chan *c, char *name, int mode, ulong perm)
{
	Node *d, *n;

	d = nodeof(c);
	if(d->kind != Kdir)
		error(Enotdir);
	if(perm & DMDIR)
		n = mknode(d, name, Kdir, DMDIR|0777);
	else
		n = mknode(d, name, Kfile, 0666);
	if(n == nil)
		error(Enomem);
	setqid(c, n);
	c->mode = openmode(mode);
	c->flag |= COPEN;
	c->offset = 0;
}

static void
aclose(Chan *c)
{
	USED(c);
}

static int
agen(Chan *c, char *name, Dirtab *tab, int ntab, int s, Dir *dp)
{
	Node *n;

	USED(tab); USED(ntab);
	n = nodeof(c);
	if(s == DEVDOTDOT){
		dirof(c, n->dotdot, dp);
		return 1;
	}
	for(n = n->down; n != nil && s > 0; n = n->next)
		s--;
	if(n == nil)
		return -1;
	if(name != nil && strcmp(name, n->name) != 0)
		return 0;
	dirof(c, n, dp);
	return 1;
}

static long
part(void *va, long n, vlong off, uchar *data, ulong len)
{
	if(off < 0 || off >= len)
		return 0;
	if(n > len - off)
		n = len - off;
	memmove(va, data + off, n);
	return n;
}

static long
aread(Chan *c, void *va, long n, vlong off)
{
	Node *f;
	char buf[64];

	f = nodeof(c);
	switch(f->kind){
	case Kdir:
		return devdirread(c, va, n, nil, 0, agen);
	case Kfile:
		return part(va, n, off, f->data, f->len);
	case Krandom:
		host_random(va, n);
		return n;
	case Knew:
		snprint(buf, sizeof buf, "0 0 0 0 0 0 %d %d\n", app_width, app_height);
		return part(va, n, off, (uchar*)buf, strlen(buf));
	case Kmouse:
		return app_takeinput(va, n);
	case Kcons:
	case Knull:
		return 0;
	}
	error(Eperm);
	return 0;
}

static long
awrite(Chan *c, void *va, long n, vlong off)
{
	Node *f;
	char path[256];
	int w, h, r[4];
	uchar *px;

	f = nodeof(c);
	switch(f->kind){
	case Kfile:
		if(off < 0 || off + n > 16*1024*1024)
			error(Etoobig);
		if(off + n > f->len && setsize(f, off + n) < 0)
			error(Enomem);
		memmove(f->data + off, va, n);
		if(host_kept(pathof(f, path, sizeof path), f->data, f->len) < 0)
			error("the page cannot keep this file");
		return n;
	case Kdata:
		if(draw9_exec(va, n) < 0)
			error(draw9_error());
		if(draw9_damage(r)){
			px = draw9_screen(&w, &h);
			host_draw(px, w, h, r);
		}
		return n;
	case Kscene:
		host_scene(va, n);
		return n;
	case Kcons:
		host_console(va, n);
		return n;
	case Knull:
		return n;
	}
	error(Eperm);
	return 0;
}

static void
aremove(Chan *c)
{
	USED(c);
	error(Eperm);
}

static int
awstat(Chan *c, uchar *dp, int n)
{
	USED(c); USED(dp); USED(n);
	error(Eperm);
	return 0;
}

Dev appdevtab = {
	'D',
	"app",

	devinit,
	aattach,
	awalk,
	astat,
	aopen,
	acreate,
	aclose,
	aread,
	devbread,
	awrite,
	devbwrite,
	aremove,
	awstat,
};

Dev *devtab[] =
{
	&appdevtab,
	nil,
};

void
links(void)
{
}
