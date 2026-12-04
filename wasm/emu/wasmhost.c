/*
 * disvm for wasm: the runner's entry point, its outer namespace and
 * the contained namespace the applet is given.
 *
 * The shape is disvm.c on ARM64, with two differences that matter:
 *
 *   - #D is the root instead of #U.  It serves the embedded modules
 *     and the console, and its /transport file is a 9P byte stream to
 *     the JavaScript DOM server.  The outer layer mounts that server
 *     at /dom.
 *
 *   - The applet runs in a second Pgrp.  The outer layer opens the
 *     channels it wants to expose (the span and button directories)
 *     while it still owns the /dom mount, then switches to the
 *     applet's namespace and mounts those channels at /ui/count and
 *     /ui/inc.  The applet's root is a fresh #D attach with no /dom
 *     mount, so a path like /dom/html/... cannot resolve no matter
 *     what the applet calls: containment is the mount table, not a
 *     check the applet could bypass.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "interp.h"

#undef	mallocz

/* emu globals its runtime expects */
Procs	procs;
char	*eve = "browser";
char	*hosttype = "wasm";
char	*cputype = "wasm";
int	dflag;
int	vflag;
int	bflag = 1;
int	sflag;
int	qflag;
int	Xsize = 640;
int	Ysize = 480;
ulong	displaychan;
char	*tkfont;
int	tkstylus;
int	xtblbit;

Proc	**Xup;

/* the outer namespace, which alone may open #D/transport */
Pgrp	*wasm_outerpgrp;

/* host imports (the worker's glue provides these) */
extern	long	host_millisec(void);
extern	void	host_sleep(int);
extern	void	host_yield(void);
extern	void	host_console(void*, long);
extern	void	host_9p_read(void*, long);	/* unused here; #D owns it */
extern	void	host_log(void*, long);

typedef struct Embedded Embedded;
struct Embedded
{
	char	*name;
	uchar	*data;
	int	len;
};
extern Embedded	embedded[];
extern int	nembedded;

static jmp_buf	exitjmp;
static int	exited;
static char	exitmsg[64];

char*
emu_strdup(const char *s)
{
	char *p;
	ulong n;

	n = strlen((char*)s) + 1;
	p = malloc(n);
	if(p != nil)
		memmove(p, s, n);
	return p;
}

void
_exits(char *msg)
{
	if(msg != nil && *msg != 0)
		snprint(exitmsg, sizeof exitmsg, "%s", msg);
	exited = 1;
	longjmp(exitjmp, 1);
}

void
exits(char *msg)
{
	_exits(msg);
	for(;;)
		;
}

int
emu_segflush(void *v, ulong n)
{
	USED(v); USED(n);
	return 0;
}

void
nofence(void)
{
}

void	(*emu_coherence)(void);

static int
opencons(void)
{
	if(kopen("/dev/cons", OREAD) != 0)
		return -1;
	kopen("/dev/cons", OWRITE);
	kopen("/dev/cons", OWRITE);
	return 0;
}

/* The namespace root: #D, named "/". */
static int
setroot(Pgrp *pg)
{
	Pgrp *save;

	save = up->env->pgrp;
	up->env->pgrp = pg;
	if(waserror()){
		fprint(2, "setroot: namec #D failed: %s\n", up->env->errstr);
		up->env->pgrp = save;
		return -1;
	}
	pg->slash = namec("#D", Atodir, 0, 0);
	cnameclose(pg->slash->name);
	pg->slash->name = newcname("/");
	pg->dot = cclone(pg->slash);
	poperror();
	up->env->pgrp = save;
	return 0;
}

typedef struct Bind Bind;
struct Bind
{
	char	*src;
	char	*dst;
};

/*
 * The bind manifest.  This is the whole page-structure knowledge in
 * the system: the applet never sees these paths.
 */
static Bind manifest[] = {
	{ "/dom/html/body/div[1]/span[1]",	"/ui/count" },
	{ "/dom/html/body/div[1]/button[1]",	"/ui/inc" },
};

static Chan*
opensrc(char *path)
{
	return namec(path, Atodir, 0, 0);
}

/*
 * Mount the JavaScript DOM server in the outer namespace, open the
 * semantic channels, then build the applet's namespace from a fresh #D
 * attach and mount only those channels.
 */
static Pgrp*
outer_and_applet(int contained)
{
	Pgrp *outer, *app;
	Chan *src[nelem(manifest)];
	Chan *dst;
	int fd, i;

	outer = up->env->pgrp;
	wasm_outerpgrp = outer;

	if(setroot(outer) < 0)
		panic("setting root");
	/* console is opened in the outer namespace; the fd group is shared */
	if(opencons() < 0)
		fprint(2, "disvm: no console\n");

	/* the JS /dom server over #D/transport, mounted at /dom */
	fd = kopen("#D/transport", ORDWR);
	if(fd < 0)
		panic("open #D/transport: %r");
	if(kmount(fd, -1, "/dom", MREPL, "") < 0)
		panic("mount /dom: %r");
	kclose(fd);

	/* resolve the channels the applet will be allowed to see */
	for(i = 0; i < nelem(manifest); i++){
		src[i] = opensrc(manifest[i].src);
		if(src[i] == nil)
			panic("open %s: %r", manifest[i].src);
	}

	if(!contained)
		return outer;

	/* the applet's own root, with no /dom mount */
	app = newpgrp();
	if(setroot(app) < 0)
		panic("setting applet root");

	up->env->pgrp = app;
	for(i = 0; i < nelem(manifest); i++){
		dst = namec(manifest[i].dst, Atodir, 0, 0);
		if(dst == nil)
			panic("applet mount point %s: %r", manifest[i].dst);
		cmount(src[i], dst, MREPL, nil);
		cclose(dst);
		cclose(src[i]);
	}
	return app;
}

/*
 * disvm_start(module index, contained)
 *
 * Exported for the JS glue.  contained == 0 leaves the applet in the
 * outer namespace (the stock domcount test, which names /dom itself);
 * contained == 1 gives it the /ui namespace above.  Either way the
 * module comes from #D's /boot.
 */
int
disvm_start(int which, int contained)
{
	Proc *p;
	Proc *upstore;
	Osenv *e;
	Pgrp *app;
	char path[128];

	Xup = &upstore;
	emu_coherence = nofence;
	exited = 0;
	exitmsg[0] = 0;
	if(which < 0 || which >= nembedded)
		return -1;

	if(setjmp(exitjmp)){
		/* the VM exited (cleanexit or a panic through exits) */
		return 0;
	}

	p = newproc();
	if(p == nil)
		return -1;
	e = p->env;
	e->fgrp = newfgrp(nil);
	e->pgrp = newpgrp();
	e->egrp = newegrp();
	if(e->fgrp == nil || e->pgrp == nil || e->egrp == nil)
		return -1;
	up = p;
	up->pid = up->sigid = 1;
	strncpy(up->text, "disvm", sizeof up->text - 1);

	quotefmtinstall();
	chandevinit();
	sysmodinit();

	app = outer_and_applet(contained);
	up->env->pgrp = app;

	snprint(path, sizeof path, "/boot/%s", embedded[which].name);
	fprint(2, "disvm: loading %s (contained=%d)\n", path, contained);
	disinit(path);
	return 0;
}

/* exported so the JS harness can name the modules in the wasm image */
int
disvm_nmodules(void)
{
	return nembedded;
}

char*
disvm_modname(int i)
{
	if(i < 0 || i >= nembedded)
		return "";
	return embedded[i].name;
}

char*
disvm_exitmsg(void)
{
	return exitmsg;
}
