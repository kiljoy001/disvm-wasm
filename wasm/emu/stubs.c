/*
 * The parts of the Inferno runtime that a headless Dis command does not
 * need yet: the host process API (spawn/pexit), the 9P namespace calls
 * libinterp still references, dynamic loading, crypto and libm.
 *
 * They exist so the runner links and runs simple modules; each is a
 * documented no-op rather than a surprise at link time.  Real
 * implementations arrive with Sys->spawn, dial and the crypto modules.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "interp.h"
#include "kernel.h"

extern	long	host_millisec(void);
extern	void	host_sleep(int);
extern	void	host_yield(void);

/* ---- errors ---- */

void
error(char *err)
{
	if(err != up->env->errstr && up->env->errstr != nil)
		kstrcpy(up->env->errstr, err, ERRMAX);
	nexterror();
}

void
errorf(char *fmt, ...)
{
	char buf[ERRMAX];
	va_list arg;

	va_start(arg, fmt);
	vseprint(buf, buf + sizeof buf, fmt, arg);
	va_end(arg);
	error(buf);
}

void
exhausted(char *resource)
{
	char buf[64];

	snprint(buf, sizeof buf, "out of %s", resource);
	error(buf);
}

void
panic(char *fmt, ...)
{
	char buf[256];
	va_list arg;

	va_start(arg, fmt);
	vseprint(buf, buf + sizeof buf, fmt, arg);
	va_end(arg);
	fprint(2, "disvm: panic: %s\n", buf);
	exits("panic");
}

/* ---- host process API ---- */

long
osmillisec(void)
{
	return host_millisec();
}

vlong
osusectime(void)
{
	return (vlong)host_millisec() * 1000;
}

int
osmillisleep(ulong ms)
{
	host_sleep((int)ms);
	return 0;
}

void
osyield(void)
{
	host_yield();
}

void
oslopri(void)
{
}

void
osenter(void)
{
}

void
osleave(void)
{
}

/*
 * The wasm runner is one cooperative thread.  A lock is never held
 * across a suspend point, so osblock/osready are bookkeeping only; a
 * blocking host read parks the whole worker while the browser stays
 * live (that is the browser host contract, not a missing thread).
 */
void
osblock(void)
{
}

void
osready(Proc *p)
{
	USED(p);
}

void
osblockr(void)
{
}

void
osreadyr(Proc *p)
{
	USED(p);
}

void
osblocksched(void)
{
}

void
osreadysched(Proc *p)
{
	USED(p);
}

/* There is no second interpreter thread in this host.  A Dis program
 * that blocks with the VM lock released (a pipe read whose writer is
 * another Prog) needs one, so say so rather than pretending. */
void
kproc(char *name, void (*fn)(void *), void *arg, int flags)
{
	USED(fn); USED(arg); USED(flags);
	panic("disvm: kproc(%s): wasm host has one VM thread", name);
}

static void
threadexit(void)
{
	_exits("");
}

void
oshostintr(Proc *p)
{
	USED(p);
}

void
oslongjmp(void *regs, osjmpbuf env, int val)
{
	USED(regs);
	longjmp(env, val);
}

void
pexit(char *msg, int freep)
{
	Proc *p;

	USED(freep);
	lock(&procs.l);
	p = up;
	if(p != nil){
		if(p->prev != nil)
			p->prev->next = p->next;
		else
			procs.head = p->next;
		if(p->next != nil)
			p->next->prev = p->prev;
		else
			procs.tail = p->prev;
	}
	unlock(&procs.l);
	_exits(msg != nil ? msg : "");
}

void
cleanexit(int x)
{
	USED(x);
	threadexit();
}

void
setid(char *name, int owner)
{
	USED(name);
	USED(owner);
}

void
rerrstr(char *buf, uint n)
{
	if(up != nil && up->env != nil && up->env->errstr != nil)
		kstrcpy(buf, up->env->errstr, n);
	else if(n > 0)
		buf[0] = 0;
}

/* devmnt is not linked; no chan has a mux, so chanfree's hook is a no-op. */
void
muxclose(Mnt *m)
{
	USED(m);
}

/* ---- dynamic loading (dlm-Plan9 without the kernel dynld) ---- */

void
newdyndata(Modlink *ml)
{
	USED(ml);
}

void
freedyndata(Modlink *ml)
{
	USED(ml);
}

Module *
newdyncode(int type, char *path, Dir *d)
{
	USED(type); USED(path); USED(d);
	return nil;
}

void
freedyncode(Module *m)
{
	USED(m);
}

int
dynldable(int type)
{
	USED(type);
	return 0;
}

int
compile(Module *m, int type, Modlink *ml)
{
	USED(m); USED(type); USED(ml);
	return -1;
}

void
modinit(void)
{
}

WORD
modstatus(REG *r, char *msg, int n)
{
	USED(r); USED(msg); USED(n);
	return 0;
}

/* ---- libm ---- */

double	__ieee754_acos(double x) { USED(x); return 0; }
double	__ieee754_acosh(double x) { USED(x); return 0; }
double	__ieee754_asin(double x) { USED(x); return 0; }
double	__ieee754_atanh(double x) { USED(x); return 0; }
double	__ieee754_atan2(double x, double y) { USED(x); USED(y); return 0; }
double	__ieee754_cosh(double x) { USED(x); return 0; }
double	__ieee754_exp(double x) { USED(x); return 0; }
double	__ieee754_fmod(double x, double y) { USED(x); USED(y); return 0; }
double	__ieee754_hypot(double x, double y) { USED(x); USED(y); return 0; }
double	__ieee754_j0(double x) { USED(x); return 0; }
double	__ieee754_j1(double x) { USED(x); return 0; }
double	__ieee754_jn(int n, double x) { USED(n); USED(x); return 0; }
double	__ieee754_lgamma_r(double x, int *s) { USED(x); if(s) *s = 1; return 0; }
double	__ieee754_log(double x) { USED(x); return 0; }
double	__ieee754_log10(double x) { USED(x); return 0; }
double	__ieee754_pow(double x, double y) { USED(x); USED(y); return 0; }
double	__ieee754_remainder(double x, double y) { USED(x); USED(y); return 0; }
double	__ieee754_sinh(double x) { USED(x); return 0; }
double	__ieee754_sqrt(double x) { USED(x); return 0; }
double	__ieee754_y0(double x) { USED(x); return 0; }
double	__ieee754_y1(double x) { USED(x); return 0; }
double	__ieee754_yn(int n, double x) { USED(n); USED(x); return 0; }
double	asinh(double x) { USED(x); return 0; }
double	cbrt(double x) { USED(x); return 0; }
double	copysign(double x, double y) { USED(x); USED(y); return 0; }
double	erf(double x) { USED(x); return 0; }
double	erfc(double x) { USED(x); return 0; }
double	expm1(double x) { USED(x); return 0; }
double	fdim(double x, double y) { USED(x); USED(y); return 0; }
double	finite(double x) { USED(x); return 1; }
double	fmax(double x, double y) { USED(x); USED(y); return 0; }
double	fmin(double x, double y) { USED(x); USED(y); return 0; }
int	gfltconv(Fmt *f) { USED(f); return 0; }
int	ilogb(double x) { USED(x); return 0; }
double	log1p(double x) { USED(x); return 0; }
double	nextafter(double x, double y) { USED(x); USED(y); return 0; }
double	rint(double x) { USED(x); return 0; }
double	scalbn(double x, int n) { USED(x); USED(n); return 0; }
double	ipow10(int n) { USED(n); return 1; }
double	dot(int n, double *x, double *y) { USED(n); USED(x); USED(y); return 0; }
void	gemm(int a, int b, int c, int d, int e, double f,
             double *g, int h, double *i, int j, double k, double *l, int m)
{
	USED(a); USED(b); USED(c); USED(d); USED(e); USED(f);
	USED(g); USED(h); USED(i); USED(j); USED(k); USED(l); USED(m);
}
double	norm1(int n, double *x) { USED(n); USED(x); return 0; }
double	norm2(int n, double *x) { USED(n); USED(x); return 0; }
int	iamax(int n, double *x) { USED(n); USED(x); return 0; }
ulong	FPcontrol(ulong set, ulong mask) { USED(set); USED(mask); return 0; }
ulong	FPstatus(ulong set, ulong mask) { USED(set); USED(mask); return 0; }
ulong	getFPstatus(void) { return 0; }
ulong	getFPcontrol(void) { return 0; }
char	*g_fmt(char *b, double x, int n) { USED(x); USED(n); if(b) b[0]=0; return b; }

void
nexterror(void)
{
	oslongjmp(nil, up->estack[--up->nerr], 1);
}

int
limbosleep(ulong ms)
{
	if(ms > 0)
		sleep((int)ms);
	return 0;
}

void
dbgexit(Prog *p, int n, char *msg)
{
	USED(p); USED(n); USED(msg);
	exits("dbgexit");
}

void	(*comvec)(void);

int
mustbesigned(char *path, uchar *sig, ulong nsig, Dir *d)
{
	USED(path); USED(sig); USED(nsig); USED(d);
	return 0;
}

int
verifysigner(uchar *msg, int nmsg, uchar *sig, ulong nsig)
{
	USED(msg); USED(nmsg); USED(sig); USED(nsig);
	return 0;
}


/* ---- crypto (Sys->dial/ssl and the crypt module need a real lib) ---- */

int	aesCBCencrypt(uchar *p, int n, uchar *k) { USED(p); USED(n); USED(k); return -1; }
int	aesCBCdecrypt(uchar *p, int n, uchar *k) { USED(p); USED(n); USED(k); return -1; }
int	bfCBCencrypt(uchar *p, int n, uchar *k) { USED(p); USED(n); USED(k); return -1; }
int	bfCBCdecrypt(uchar *p, int n, uchar *k) { USED(p); USED(n); USED(k); return -1; }
void	setupAESstate(void *s, uchar *k, int n) { USED(s); USED(k); USED(n); }
void	setupBFstate(void *s, uchar *k, int n) { USED(s); USED(k); USED(n); }
void	setupDESstate(void *s, uchar *k, int n) { USED(s); USED(k); USED(n); }
void	setupIDEAstate(void *s, uchar *k, uchar *iv) { USED(s); USED(k); USED(iv); }
void	setupRC4state(void *s, uchar *k, int n) { USED(s); USED(k); USED(n); }
void	rc4(void *s, uchar *p, int n) { USED(s); USED(p); USED(n); }
void	rc4skip(void *s, int n) { USED(s); USED(n); }
void	rc4back(void *s, int n) { USED(s); USED(n); }
void	md4(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	md5(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	sha1(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	sha224(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	sha256(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	sha384(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	sha512(uchar *p, ulong n, uchar *d, uchar *s) { USED(p); USED(n); USED(d); USED(s); }
void	hmac_md5(uchar *p, ulong n, uchar *k, ulong kn, uchar *d, uchar *s) { USED(p); USED(n); USED(k); USED(kn); USED(d); USED(s); }
void	hmac_sha1(uchar *p, ulong n, uchar *k, ulong kn, uchar *d, uchar *s) { USED(p); USED(n); USED(k); USED(kn); USED(d); USED(s); }
void	genrandom(uchar *p, int n) { USED(p); USED(n); }
