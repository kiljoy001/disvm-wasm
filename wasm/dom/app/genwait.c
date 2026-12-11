/*
 * Read a generation token twice: the first read returns at once, the
 * second waits for the subtree to change. A model for a viewer that
 * sleeps on .gen instead of polling.
 */
#include <u.h>
#include <libc.h>

void
main(int argc, char **argv)
{
	char buf[64];
	int fd, n, i;
	vlong t0;

	if(argc < 2){
		fprint(2, "usage: genwait file.gen [nreads]\n");
		exits("usage");
	}
	if((fd = open(argv[1], OREAD)) < 0)
		sysfatal("open: %r");
	i = argc > 2 ? atoi(argv[2]) : 2;
	t0 = nsec();
	while(i-- > 0){
		if(seek(fd, 0, 0) < 0)
			sysfatal("seek: %r");
		n = read(fd, buf, sizeof buf - 1);
		if(n < 0)
			sysfatal("read: %r");
		buf[n] = 0;
		print("%s %s after %lldms\n", argv[1], buf,
		    (nsec() - t0) / 1000000LL);
	}
	exits(nil);
}
