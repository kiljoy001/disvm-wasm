/*
 * Devices in the wasm runner's namespace.
 *
 * #D is the browser bridge (devbridge.c): modules, console and the 9P
 * transport to the JavaScript DOM server.  #M and #s are devmnt and
 * devsrv, #| pipes, and devdup makes the console fds.  There is no
 * host file system device: the applet's whole world is #D plus what the
 * outer layer mounts into it.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"

extern Dev bridgedevtab, mntdevtab, srvdevtab, pipedevtab, dupdevtab;

Dev *devtab[] =
{
	&bridgedevtab,
	&mntdevtab,
	&srvdevtab,
	&pipedevtab,
	&dupdevtab,
	nil,
};

void
links(void)
{
}

/* devdup's /fd/N/ctl listing wants devprog's formatter; there is no
 * /fd tree to list. */
int
progfdprint(Chan *c, int fd, int w, char *s, int ns)
{
	USED(c); USED(fd); USED(w); USED(s); USED(ns);
	return 0;
}
