/*
 * The exported tree.
 *
 * #D already owns the framebuffer, the count widget and the hit test.
 * This file gives those same files to the network: the drawn UI is not
 * a thing the web page owns, it is a device, and a device can be
 * mounted.
 *
 *	/count/text	the number the widget shows, read/write
 *	/inc/event	read blocks for a click, write is a click
 *	/screen		the RGBA framebuffer, read-only
 *
 * The applet and the 9P client are peers: both name the same files.
 * The applet reaches them through the /ui binds; the network reaches
 * them through this tree.
 */
#include "p9.h"
#include "draw.h"
#include <string.h>

static P9Node counttext;	/* forward, readcount updates its length */

static long
readcount(P9Conn *c, P9Node *n, uchar *buf, long len, uint64_t off)
{
	long m;
	char *s;

	USED(c);
	s = draw_text();
	m = strlen(s);
	n->length = m;
	if(off < 0 || off >= m)
		return 0;
	m -= off;
	if(m > len)
		m = len;
	memmove(buf, s+off, m);
	return m;
}

static long
writecount(P9Conn *c, P9Node *n, const uchar *buf, long len, uint64_t off)
{
	char s[32];

	USED(c); USED(n); USED(off);
	if(len >= sizeof s)
		len = sizeof s - 1;
	memmove(s, buf, len);
	s[len] = 0;
	draw_set_count(s);
	n->length = strlen(draw_text());
	return len;
}

static long
readscreen(P9Conn *c, P9Node *n, uchar *buf, long len, uint64_t off)
{
	long m;

	USED(c); USED(n);
	m = draw_screensize();
	if(off < 0 || off >= m)
		return 0;
	m -= off;
	if(m > len)
		m = len;
	memmove(buf, draw_screen()+off, m);
	return m;
}

static P9Node screen = {
	"screen", 2, 0444, P9KFILE, nil, nil, 0, readscreen, nil, nil, 0
};

static P9Node counttext = {
	"text", 4, 0666, P9KFILE, nil, nil, 0, readcount, writecount, nil, 0
};
static P9Node *countkids[] = { &counttext };
static P9Node countdir = {
	"count", 3, P9_DMDIR|0555, P9KDIR, nil, countkids, 1, nil, nil, nil, 0
};

static P9Node incevent = {
	"event", 6, 0666, P9KBUTTON, nil, nil, 0, nil, nil, (void*)0, 0
};
static P9Node *inckids[] = { &incevent };
static P9Node incdir = {
	"inc", 5, P9_DMDIR|0555, P9KDIR, nil, inckids, 1, nil, nil, nil, 0
};

static P9Node *rootkids[] = { &countdir, &incdir, &screen };
static P9Node root = {
	"/", 1, P9_DMDIR|0555, P9KDIR, nil, rootkids, 3, nil, nil, nil, 0
};

void
p9_tree_init(P9Node **r)
{
	counttext.parent = &countdir;
	incevent.parent = &incdir;
	countdir.parent = &root;
	incdir.parent = &root;
	screen.parent = &root;
	screen.length = draw_screensize();
	counttext.length = strlen(draw_text());
	*r = &root;
}
