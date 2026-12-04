/*
 * The wasm runner's only device.
 *
 * #D owns the canvas, the drawn widgets and the event files.  There is
 * no #U, no host file system, no 9P client and no network: the demo
 * applet sees #D's /boot modules, /dev/cons and the /ui binds the outer
 * layer placed there.
 */
#include "dat.h"
#include "fns.h"
#include "error.h"

extern Dev bridgedevtab;

Dev *devtab[] =
{
	&bridgedevtab,
	nil,
};

void
links(void)
{
}
