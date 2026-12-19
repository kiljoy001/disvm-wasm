/*
 * Host services for the native (i386 Linux) DisVM harness.
 *
 * The VM sources are the same freestanding ones the wasm build uses; only
 * the six browser imports become direct host calls.  The exit marker is
 * written straight to fd 2 so it does not mix with the module's console
 * output on fd 1.
 */
#include <u.h>
#include <kern.h>
#include <libc.h>

extern long syscall(long, ...);
#if defined(__x86_64__)
#define NATIVE_WRITE 1
#else
#define NATIVE_WRITE 4
#endif

long
host_millisec(void)
{
	return 0;
}

void
host_sleep(int ms)
{
	USED(ms);
}

void
host_yield(void)
{
}

void
host_flush(void *p, int w, int h, int stride)
{
	USED(p);
	USED(w);
	USED(h);
	USED(stride);
}

int
host_event_read(void *p)
{
	USED(p);
	return 0;
}

void
host_console(void *p, long n)
{
	long r;

	r = syscall(NATIVE_WRITE, 1, p, n);
	USED(r);
}

void
host_marker(char *s)
{
	long n;
	long r;

	n = strlen(s);
	r = syscall(NATIVE_WRITE, 2, s, n);
	USED(r);
}
