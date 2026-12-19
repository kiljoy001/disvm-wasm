/*
 * Host symbols the wasm profile leaves out because their callers are only
 * reachable from builtins that profile does not link, or because the wasm
 * host's allow-undefined link drops them.  The native link is strict, so
 * name the few that remain reachable from the conformance $Sys table.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"
#include "interp.h"

ulong	kerndate = 0;

int
kdial(char *addr, char *local, char *dir, int *cfdp)
{
	USED(addr); USED(local); USED(dir); USED(cfdp);
	return -1;
}

int
kannounce(char *addr, char *dir)
{
	USED(addr); USED(dir);
	return -1;
}

int
klisten(char *dir, char *newdir)
{
	USED(dir); USED(newdir);
	return -1;
}

Chan*
mntauth(Chan *c, char *spec)
{
	USED(c); USED(spec);
	return nil;
}

long
mntversion(Chan *c, char *version, int msize, int returnlen)
{
	USED(c); USED(version); USED(msize); USED(returnlen);
	return 0;
}

int
export(int fd, char *dir, int flag)
{
	USED(fd); USED(dir); USED(flag);
	return -1;
}

int
srvf2c(char *dir, char *file, void *io)
{
	USED(dir); USED(file); USED(io);
	return -1;
}

extern double pow(double, double);

double
pow10(int n)
{
	return n < 0 ? 1.0/pow(10.0, -n) : pow(10.0, n);
}
