/*
 * The freestanding C library the wasm runner needs.
 *
 * Everything here is either pure computation (mem/string), a wasm
 * instruction (sbrk through memory.grow), or a call into the browser
 * for the few things only a host knows (the clock).  Allocation itself
 * is purgatorio's pool in emu/port/alloc.c, which lib9.h renames to
 * emu_malloc/emu_free so host-allocated and VM-allocated memory are the
 * same heap.
 */
#include <u.h>
#include <kern.h>
#include <libc.h>

extern long host_millisec(void);
extern void host_sleep(int);
extern void host_console(void*, long);

void*
memset(void *v, int c, ulong n)
{
	uchar *p;

	for(p = v; n > 0; n--)
		*p++ = c;
	return v;
}

void*
memmove(void *v, void *s, ulong n)
{
	uchar *d, *p;

	d = v;
	p = s;
	if(p < d) {
		for(p += n, d += n; n > 0; n--)
			*--d = *--p;
	} else {
		for(; n > 0; n--)
			*d++ = *p++;
	}
	return v;
}

void*
memcpy(void *v, void *s, ulong n)
{
	return memmove(v, s, n);
}

int
memcmp(void *a, void *b, ulong n)
{
	uchar *p, *q;

	p = a;
	q = b;
	for(; n > 0; n--, p++, q++)
		if(*p != *q)
			return *p - *q;
	return 0;
}

void*
memchr(void *v, int c, ulong n)
{
	uchar *p;

	for(p = v; n > 0; n--, p++)
		if(*p == c)
			return p;
	return nil;
}

void*
memccpy(void *v, void *s, int c, ulong n)
{
	uchar *d, *p;

	d = v;
	p = s;
	for(; n > 0; n--) {
		*d++ = *p;
		if(*p++ == c)
			return d;
	}
	return nil;
}

long
strlen(char *s)
{
	char *p;

	for(p = s; *p != 0; p++)
		;
	return p - s;
}

char*
strcpy(char *d, char *s)
{
	char *r;

	r = d;
	while((*d++ = *s++) != 0)
		;
	return r;
}

char*
strncpy(char *d, char *s, long n)
{
	char *r;

	r = d;
	while(n > 0 && (*d++ = *s++) != 0)
		n--;
	while(n-- > 0)
		*d++ = 0;
	return r;
}

char*
strcat(char *d, char *s)
{
	strcpy(d + strlen(d), s);
	return d;
}

char*
strncat(char *d, char *s, long n)
{
	char *p;

	p = d + strlen(d);
	while(n-- > 0 && (*p = *s++) != 0)
		p++;
	*p = 0;
	return d;
}

int
strcmp(char *a, char *b)
{
	while(*a == *b) {
		if(*a == 0)
			return 0;
		a++;
		b++;
	}
	return (uchar)*a - (uchar)*b;
}

int
strncmp(char *a, char *b, long n)
{
	for(; n > 0; n--, a++, b++) {
		if(*a != *b)
			return (uchar)*a - (uchar)*b;
		if(*a == 0)
			return 0;
	}
	return 0;
}

char*
strchr(char *s, int c)
{
	for(; *s != 0; s++)
		if(*s == c)
			return s;
	return c == 0 ? s : nil;
}

char*
strrchr(char *s, int c)
{
	char *p;

	p = nil;
	for(; *s != 0; s++)
		if(*s == c)
			p = s;
	return c == 0 ? s : p;
}

char*
strstr(char *s, char *t)
{
	long n;

	if(t == nil || *t == 0)
		return s;
	n = strlen(t);
	for(; *s != 0; s++)
		if(strncmp(s, t, n) == 0)
			return s;
	return nil;
}

char*
strpbrk(char *s, char *t)
{
	for(; *s != 0; s++)
		if(strchr(t, *s) != nil)
			return s;
	return nil;
}

long
strspn(char *s, char *t)
{
	char *p;

	for(p = s; *p != 0 && strchr(t, *p) != nil; p++)
		;
	return p - s;
}

long
strcspn(char *s, char *t)
{
	char *p;

	for(p = s; *p != 0 && strchr(t, *p) == nil; p++)
		;
	return p - s;
}

char*
strecpy(char *d, char *e, char *s)
{
	if(d >= e)
		return d;
	while(d < e - 1 && *s != 0)
		*d++ = *s++;
	*d = 0;
	return d;
}

char*
strtok(char *s, char *t)
{
	static char *p;

	if(s != nil)
		p = s;
	if(p == nil)
		return nil;
	p += strspn(p, t);
	if(*p == 0)
		return nil;
	s = p;
	p += strcspn(p, t);
	if(*p != 0)
		*p++ = 0;
	return s;
}

int
tolower(int);

int
cistrncmp(char *a, char *b, int n)
{
	for(; n > 0; n--, a++, b++) {
		if(tolower(*a) != tolower(*b))
			return tolower(*a) - tolower(*b);
		if(*a == 0)
			return 0;
	}
	return 0;
}

int
cistrcmp(char *a, char *b)
{
	return cistrncmp(a, b, 0x7fffffff);
}

char*
cistrstr(char *s, char *t)
{
	int n;

	n = strlen(t);
	for(; *s != 0; s++)
		if(cistrncmp(s, t, n) == 0)
			return s;
	return nil;
}

int
tolower(int c)
{
	if(c >= 'A' && c <= 'Z')
		return c - 'A' + 'a';
	return c;
}

/* A small strtod: the float formatter uses it to read back its own
 * decimal digits, so the grammar is digits, fraction, exponent. */
double
strtod(char *s, char **ep)
{
	double v, scale;
	int neg, any;

	v = 0;
	neg = 0;
	any = 0;
	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	if(*s == '-' || *s == '+')
		neg = *s++ == '-';
	for(; *s >= '0' && *s <= '9'; s++, any = 1)
		v = v * 10 + (*s - '0');
	if(*s == '.') {
		s++;
		scale = 0.1;
		for(; *s >= '0' && *s <= '9'; s++, any = 1) {
			v += (*s - '0') * scale;
			scale *= 0.1;
		}
	}
	if(any && (*s == 'e' || *s == 'E')) {
		int e, en;

		s++;
		en = 0;
		if(*s == '-' || *s == '+')
			en = *s++ == '-';
		e = 0;
		for(; *s >= '0' && *s <= '9'; s++)
			e = e * 10 + (*s - '0');
		while(e-- > 0)
			v = en ? v / 10 : v * 10;
	}
	if(ep != nil)
		*ep = s;
	return neg ? -v : v;
}

long
strtol(char *s, char **ep, int base)
{
	long v;
	int neg, d;

	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	neg = 0;
	if(*s == '-' || *s == '+'){
		neg = *s == '-';
		s++;
	}
	if(base == 0){
		base = 10;
		if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')){
			base = 16;
			s += 2;
		} else if(s[0] == '0')
			base = 8;
	}
	v = 0;
	for(;;){
		if(*s >= '0' && *s <= '9')
			d = *s - '0';
		else if(*s >= 'a' && *s <= 'z')
			d = *s - 'a' + 10;
		else if(*s >= 'A' && *s <= 'Z')
			d = *s - 'A' + 10;
		else
			break;
		if(d >= base)
			break;
		v = v * base + d;
		s++;
	}
	if(ep != nil)
		*ep = s;
	return neg ? -v : v;
}

vlong
nsec(void)
{
	return (vlong)host_millisec() * 1000000;
}

int
sleep(long ms)
{
	host_sleep(ms);
	return 0;
}

/* lib9's fprint writes to a host descriptor; there is no host file
 * system, so 1 and 2 go to the console and a read is empty. */
long
write(int fd, void *v, long n)
{
	if(fd >= 1)
		host_console(v, n);
	return n;
}

long
read(int fd, void *v, long n)
{
	USED(fd); USED(v); USED(n);
	return 0;
}

int
open(char *path, int mode)
{
	USED(path); USED(mode);
	return -1;
}

int
close(int fd)
{
	USED(fd);
	return 0;
}

int
getpid(void)
{
	return 1;
}

int
getppid(void)
{
	return 0;
}

int
getuid(void)
{
	return 0;
}

int
getgid(void)
{
	return 0;
}

char*
getuser(void)
{
	return "browser";
}

void
abort(void)
{
	__builtin_trap();
}

static char errbuf[128];

char*
wasm_errstr(void)
{
	return errbuf;
}

void
werrstr(char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vsnprint(errbuf, sizeof errbuf, fmt, ap);
	va_end(ap);
}

/* rerrstr lives in stubs.c, where it can read up->env->errstr. */

char*
strerror(int e)
{
	USED(e);
	return errbuf;
}

/*
 * The pool allocator asks for raw arenas.  wasm memory grows in pages
 * and never moves, so hand out the previous end of memory.
 */
void*
sbrk(ulong n)
{
	ulong pages, old;

	if(n == 0)
		return (void*)((ulong)__builtin_wasm_memory_size(0) * 65536);
	pages = (n + 65535) / 65536;
	old = __builtin_wasm_memory_grow(0, pages);
	if(old == (ulong)-1)
		return (void*)-1;
	return (void*)(old * 65536);
}

uintptr
getcallerpc(void *v)
{
	USED(v);
	return 0;
}

/* Single-threaded host: a lock is never contended, and a test-and-set
 * is just the check. */
int
_tas(int *p)
{
	if(*p != 0)
		return 1;
	*p = 1;
	return 0;
}


/* ---- the rest of the Plan 9 C surface the interpreter names ---- */

void
_assert(char *s)
{
	fprint(2, "assert: %s\n", s);
	abort();
}

void
FPinit(void)
{
}

void
FPsave(void *v)
{
	USED(v);
}

void
FPrestore(void *v)
{
	USED(v);
}

int
isNaN(double d)
{
	union { double d; uvlong u; } x;

	x.d = d;
	return (x.u >> 52 & 0x7ff) == 0x7ff && (x.u & ((1ULL<<52)-1)) != 0;
}

int
isInf(double d, int sign)
{
	union { double d; uvlong u; } x;

	x.d = d;
	if((x.u >> 52 & 0x7ff) != 0x7ff || (x.u & ((1ULL<<52)-1)) != 0)
		return 0;
	if(sign > 0)
		return (x.u >> 63) == 0;
	if(sign < 0)
		return (x.u >> 63) != 0;
	return 1;
}

double
frexp(double d, int *e)
{
	union { double d; uvlong u; } x;
	int ex;

	x.d = d;
	ex = (x.u >> 52) & 0x7ff;
	if(ex == 0x7ff){
		*e = 0;
		return d;
	}
	if(ex == 0){
		if(d == 0){
			*e = 0;
			return 0;
		}
		d *= 0x1p54;
		x.d = d;
		ex = ((x.u >> 52) & 0x7ff) - 54;
	}
	*e = ex - 1022;
	x.u = (x.u & ~(0x7ffULL << 52)) | (1022ULL << 52);
	return x.d;
}

Rune*
_runebsearch(Rune c, Rune *t, int n, int ne)
{
	Rune *p;
	int m;

	while(n > 1){
		m = n / 2;
		p = t + m * ne;
		if(c < p[0])
			n = m;
		else if(c > p[1]){
			t = p;
			n -= m;
		} else
			return p;
	}
	if(n > 0 && c >= t[0] && c <= t[1])
		return t;
	return nil;
}

ulong
strtoul(char *s, char **ep, int base)
{
	uvlong v;
	int d, neg;

	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	neg = 0;
	if(*s == '-' || *s == '+'){
		neg = *s == '-';
		s++;
	}
	if(base == 0){
		base = 10;
		if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')){
			base = 16;
			s += 2;
		} else if(s[0] == '0')
			base = 8;
	}
	v = 0;
	for(;;){
		if(*s >= '0' && *s <= '9') d = *s - '0';
		else if(*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
		else if(*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
		else break;
		if(d >= base) break;
		v = v * base + d;
		s++;
	}
	if(ep != nil) *ep = s;
	return neg ? (ulong)-v : (ulong)v;
}

vlong
strtoll(char *s, char **ep, int base)
{
	uvlong v;
	int d, neg;

	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	neg = 0;
	if(*s == '-' || *s == '+'){
		neg = *s == '-';
		s++;
	}
	if(base == 0){
		base = 10;
		if(s[0] == '0' && (s[1] == 'x' || s[1] == 'X')){
			base = 16;
			s += 2;
		} else if(s[0] == '0')
			base = 8;
	}
	v = 0;
	for(;;){
		if(*s >= '0' && *s <= '9') d = *s - '0';
		else if(*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
		else if(*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
		else break;
		if(d >= base) break;
		v = v * base + d;
		s++;
	}
	if(ep != nil) *ep = s;
	return neg ? -(vlong)v : (vlong)v;
}

long
time(long *p)
{
	long t;

	t = host_millisec() / 1000;
	if(p != nil)
		*p = t;
	return t;
}
