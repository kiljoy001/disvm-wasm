/*
 * disvm for wasm: the runner's entry point, its outer namespace and
 * the contained namespace the applet is given.
 *
 * The JavaScript side is boot firmware (canvas pixels out, raw events
 * in).  #D owns the drawn UI.  The outer layer mounts #D's widget files
 * onto the applet's /ui namespace; the applet's own root is a fresh #D
 * attach with no /draw tree, so the binds are the only route to the
 * widgets.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "interp.h"
#include "draw.h"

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

/* the outer namespace, which alone may see #D's /draw tree */
Pgrp	*wasm_outerpgrp;

extern	long	host_millisec(void);
extern	void	host_sleep(int);
extern	void	host_yield(void);
extern	int	gfltconv(Fmt*);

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
static char	exitmsg[64];
int		wasm_instruction_budget = -1;
int		wasm_limit_hit;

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

static int
setroot(Pgrp *pg)
{
	Pgrp *save;

	save = up->env->pgrp;
	up->env->pgrp = pg;
	if(waserror()){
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
 * The whole layout knowledge in the system.  The applet never sees
 * these paths, and there are no page/XPath names anywhere.
 */
static Bind manifest[] = {
	{ "/draw/count",	"/ui/count" },
	{ "/draw/inc",		"/ui/inc" },
};

static Pgrp*
outer_and_applet(int contained)
{
	Pgrp *outer, *app;
	Chan *src[nelem(manifest)];
	Chan *dst;
	int i;

	outer = up->env->pgrp;
	wasm_outerpgrp = outer;
	if(setroot(outer) < 0)
		panic("setting root");
	if(opencons() < 0)
		fprint(2, "disvm: no console\n");

	draw_init();

	if(!contained)
		return outer;

	for(i = 0; i < nelem(manifest); i++){
		src[i] = namec(manifest[i].src, Atodir, 0, 0);
		if(src[i] == nil)
			panic("open %s: %r", manifest[i].src);
	}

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
 * Exported for the boot firmware.  contained == 0 leaves the applet in
 * the outer namespace (the control case); contained == 1 gives it the
 * fresh #D root with only the /ui binds.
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
	exitmsg[0] = 0;
	wasm_limit_hit = 0;
	if(which < 0 || which >= nembedded)
		return -1;

	if(setjmp(exitjmp))
		return 0;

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
#ifdef WASM_MATH
	mathmodinit();
#else
	fmtinstall('g', gfltconv);
	fmtinstall('G', gfltconv);
	fmtinstall('e', gfltconv);
	fmtinstall(0x00c9, gfltconv);
	fmtinstall('f', gfltconv);
#endif

	app = outer_and_applet(contained);
	up->env->pgrp = app;

	snprint(path, sizeof path, "/boot/%s", embedded[which].name);
	disinit(path);
	return 0;
}

int
disvm_set_instruction_budget(int n)
{
	wasm_instruction_budget = n;
	wasm_limit_hit = 0;
	return 0;
}

int
disvm_limit_hit(void)
{
	return wasm_limit_hit;
}

/* exported so the firmware and tests can name the modules */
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

#ifdef WASM_FUZZ
/*
 * Loader-only fuzzing surface.  JS writes bytes into fuzzbuf and calls
 * disvm_fuzz_parse; parsemod runs the same parser as the runner, wrapped
 * in waserror so a malformed image returns an error instead of trapping.
 */
extern Module*	parsemod(char*, uchar*, ulong, Dir*);
extern void	unload(Module*);

static Proc	*fuzzupstore;
static uchar	fuzzbuf[64 * 1024];
static char	fuzzerr[128];
static int	fuzzready;

static int
fuzzinit(void)
{
	Proc *p;
	Osenv *e;

	if(fuzzready)
		return 0;
	Xup = &fuzzupstore;
	emu_coherence = nofence;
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
	strncpy(up->text, "disvm-fuzz", sizeof up->text - 1);
	quotefmtinstall();
	sysmodinit();
	fuzzready = 1;
	return 0;
}

extern void	wasm_run_blob(uchar*, int);

int
disvm_start_blob(int len)
{
	Proc *p;
	Proc *upstore;
	Osenv *e;
	Pgrp *app;

	if(len < 0 || len > (int)sizeof fuzzbuf)
		return -2;
	Xup = &upstore;
	emu_coherence = nofence;
	exitmsg[0] = 0;
	wasm_limit_hit = 0;
	if(setjmp(exitjmp))
		return 0;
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
	strncpy(up->text, "disvm-blob", sizeof up->text - 1);
	quotefmtinstall();
	chandevinit();
	sysmodinit();
#ifdef WASM_MATH
	mathmodinit();
#else
	fmtinstall('g', gfltconv);
	fmtinstall('G', gfltconv);
	fmtinstall('e', gfltconv);
	fmtinstall(0x00c9, gfltconv);
	fmtinstall('f', gfltconv);
#endif
	app = outer_and_applet(0);
	up->env->pgrp = app;
	wasm_run_blob(fuzzbuf, len);
	return 0;
}

int
disvm_fuzz_buffer(void)
{
	return (int)(ulong)fuzzbuf;
}

int
disvm_fuzz_capacity(void)
{
	return (int)sizeof fuzzbuf;
}

char*
disvm_fuzz_error(void)
{
	return fuzzerr;
}

int
disvm_fuzz_parse(int len)
{
	Module *m;
	Dir d;

	if(len < 0 || len > (int)sizeof fuzzbuf)
		return -2;
	if(fuzzinit() < 0)
		return -2;
	memset(&d, 0, sizeof d);
	fuzzerr[0] = 0;
	if(waserror()){
		if(up != nil && up->env != nil && up->env->errstr != nil)
			snprint(fuzzerr, sizeof fuzzerr, "%s", up->env->errstr);
		return -1;
	}
	m = parsemod("/fuzz.dis", fuzzbuf, len, &d);
	poperror();
	if(m == nil){
		if(up != nil && up->env != nil && up->env->errstr != nil)
			snprint(fuzzerr, sizeof fuzzerr, "%s", up->env->errstr);
		return 1;
	}
	unload(m);
	fuzzerr[0] = 0;
	return 0;
}
#endif
