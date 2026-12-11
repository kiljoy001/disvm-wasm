/*
 * The backplane tree:
 *
 *	/whoami		the site number of this connection
 *	/site/0/button	read blocks for a click; write is a click
 *	/site/1/button
 *
 * No event types, no device callbacks.  A click is a write of
 * "click\n" to a file; the peer is blocked in a read of the same file.
 */
#include "p9.h"

static long
readwho(P9Conn *c, P9Node *n, uchar *buf, long len, uint64_t off)
{
	USED(n);
	if(c == nil || off != 0 || len < 1)
		return 0;
	buf[0] = '0' + (c->who % 10);
	return 1;
}

static P9Node whoami = { "whoami", 2, 0444, P9KFILE, nil, nil, 0,
	readwho, nil, nil };

static P9Node button0 = { "button", 3, 0666, P9KBUTTON, nil, nil, 0,
	nil, nil, (void*)0 };
static P9Node *kids0[] = { &button0 };
static P9Node site0 = { "0", 5, P9_DMDIR|0555, P9KDIR, nil, kids0, 1,
	nil, nil, nil };

static P9Node button1 = { "button", 6, 0666, P9KBUTTON, nil, nil, 0,
	nil, nil, (void*)1 };
static P9Node *kids1[] = { &button1 };
static P9Node site1 = { "1", 8, P9_DMDIR|0555, P9KDIR, nil, kids1, 1,
	nil, nil, nil };

static P9Node *sitekids[] = { &site0, &site1 };
static P9Node site = { "site", 9, P9_DMDIR|0555, P9KDIR, nil, sitekids, 2,
	nil, nil, nil };

static P9Node *rootkids[] = { &whoami, &site };
static P9Node root = { "/", 1, P9_DMDIR|0555, P9KDIR, nil, rootkids, 2,
	nil, nil, nil };

void
p9_tree_init(P9Node **r)
{
	button0.parent = &site0;
	button1.parent = &site1;
	site0.parent = &site;
	site1.parent = &site;
	site.parent = &root;
	whoami.parent = &root;
	*r = &root;
}
