/*
 * Native command-line runner for the C DisVM conformance corpus.
 *
 *   disvm-native module.dis [budget]
 *
 * A module whose basename is embedded in the conformance build runs through
 * disvm_start() so load-time diagnostics keep the "/boot/<name>" path; any
 * other image goes through disvm_start_blob().  ASan/UBSan build options are
 * in build_native.py; run_native.py checks stdout and the fd-2 EXIT line.
 */
#include <u.h>
#include <kern.h>
#include <libc.h>

extern long syscall(long, ...);
extern void host_marker(char*);
extern int disvm_start(int, int);
extern int disvm_nmodules(void);
extern char *disvm_modname(int);
extern char *disvm_exitmsg(void);
#ifdef WASM_FUZZ
extern int disvm_start_blob(int);
extern int disvm_fuzz_buffer(void);
extern int disvm_fuzz_capacity(void);
extern int disvm_fuzz_parse(int);
#endif
extern int disvm_set_instruction_budget(int);
extern int disvm_limit_hit(void);
#ifdef HAVE_REF32
extern uchar *refbase;
extern void *sbrk(ulong);
#endif

static int
myatoi(char *s)
{
	int v;

	v = 0;
	while(*s >= '0' && *s <= '9')
		v = v*10 + (*s++ - '0');
	return v;
}

static char*
baseof(char *path)
{
	char *p, *b;

	b = path;
	for(p = path; *p != 0; p++)
		if(*p == '/')
			b = p+1;
	return b;
}

static void
putint(char *b, int *n, int v)
{
	char t[16];
	int i;

	if(v < 0){
		b[(*n)++] = '-';
		v = -v;
	}
	i = 0;
	do {
		t[i++] = '0' + v%10;
		v /= 10;
	} while(v != 0);
	while(i > 0)
		b[(*n)++] = t[--i];
}

static void
marker(int rc, char *msg, int limited)
{
	char b[256];
	int n;

	n = 0;
	b[n++] = 'E'; b[n++] = 'X'; b[n++] = 'I'; b[n++] = 'T';
	b[n++] = ' '; b[n++] = 'r'; b[n++] = 'c'; b[n++] = '=';
	putint(b, &n, rc);
	b[n++] = ' '; b[n++] = 'm'; b[n++] = 's'; b[n++] = 'g'; b[n++] = '=';
	while(msg != nil && *msg != 0 && n < 240)
		b[n++] = *msg++;
	b[n++] = ' '; b[n++] = 'l'; b[n++] = 'i'; b[n++] = 'm'; b[n++] = 'i';
	b[n++] = 't'; b[n++] = '='; putint(b, &n, limited);
	b[n++] = '\n';
	b[n] = 0;
	host_marker(b);
}

int
main(int argc, char **argv)
{
#ifdef WASM_FUZZ
	long fd, n;
	uchar buf[64*1024];
	uchar *fb;
	int budget, parseonly;
#else
	int budget;
#endif
	char *base;
	int i, which, rc;

	if(argc < 2){
		fprint(2, "usage: disvm-native module.dis [budget]\n");
		return 2;
	}
	base = baseof(argv[1]);
	which = -1;
	for(i = 0; i < disvm_nmodules(); i++)
		if(strcmp(disvm_modname(i), base) == 0){
			which = i;
			break;
		}

#ifdef WASM_FUZZ
	fd = syscall(5, argv[1], 0, 0);
	if(fd < 0){
		fprint(2, "open %s failed\n", argv[1]);
		return 2;
	}
	n = 0;
	for(;;){
		long r;

		if(n >= (long)sizeof buf)
			break;
		r = syscall(3, fd, buf+n, sizeof buf - n);
		if(r <= 0)
			break;
		n += r;
	}
	syscall(6, fd);

	parseonly = 0;
	budget = 0;
	if(argc > 2 && strcmp(argv[2], "parse") == 0)
		parseonly = 1;
	else if(argc > 2)
		budget = myatoi(argv[2]);

	fb = (uchar*)(ulong)disvm_fuzz_buffer();
	if(n > disvm_fuzz_capacity()){
		fprint(2, "module too large\n");
		return 2;
	}
	memmove(fb, buf, n);

	if(parseonly){
		rc = disvm_fuzz_parse((int)n);
		marker(rc, disvm_exitmsg(), 0);
		return 0;
	}

	if(budget > 0)
		disvm_set_instruction_budget(budget);
	if(which >= 0)
		rc = disvm_start(which, 0);
	else
		rc = disvm_start_blob((int)n);
	marker(rc, disvm_exitmsg(), disvm_limit_hit());
#else
	if(which < 0){
		fprint(2, "no embedded module %s\n", base);
		return 2;
	}
#ifdef HAVE_REF32
	refbase = (uchar*)sbrk(0);
#endif
	budget = argc > 2 ? myatoi(argv[2]) : 0;
	if(budget > 0)
		disvm_set_instruction_budget(budget);
	rc = disvm_start(which, 0);
	marker(rc, disvm_exitmsg(), disvm_limit_hit());
#endif
	return 0;
}
