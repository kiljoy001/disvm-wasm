/*
 * 9P over the host's sockets.
 *
 * The host does not parse 9P.  It hands us bytes and asks us to serve
 * one message at a time; replies go back through p9_net_out.  A read
 * that has to wait (the button) parks its tag in the connection's
 * pending table and is completed later by p9_net_click, so no handler
 * ever blocks the interpreter.
 *
 * Everything here runs on the VM thread, called from the host's event
 * wait.  That is why the VM can sit in read() on /ui/inc/event and
 * still answer a Plan 9 mount within a scheduling quantum.
 */
#include "p9.h"
#include "export.h"
#include "draw.h"
#include <string.h>

#define INMAX	(P9_MAXMSG*5)
#define OUTMAX	(P9_MAXMSG+8)

typedef struct Net Net;
struct Net {
	P9Conn	conn;
	P9Chan	chan;
	uchar	in[INMAX];
	long	inlen;
	uchar	out[OUTMAX];
	long	outlen;
	int	used;
};

static Net		net[P9_MAXCONN];
static P9Server		srv;
static uchar		scratch[P9_MAXMSG+8];
static int		clickpending;

static uint32_t
le32(uchar *p)
{
	return p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24);
}

static long
netread(P9Chan *c, void *v, long n)
{
	Net *nt;

	nt = c->aux;
	if(nt->inlen <= 0)
		return 0;
	if(n > nt->inlen)
		n = nt->inlen;
	memmove(v, nt->in, n);
	memmove(nt->in, nt->in+n, nt->inlen-n);
	nt->inlen -= n;
	return n;
}

static long
netwrite(P9Chan *c, const void *v, long n)
{
	Net *nt;

	nt = c->aux;
	if(nt->outlen + n > (long)sizeof nt->out)
		return -1;
	memmove(nt->out+nt->outlen, v, n);
	nt->outlen += n;
	return n;
}

static void
clickhook(uint32_t site)
{
	/*
	 * p9.c queues a click when no reader is waiting.  For the exported
	 * UI we do not want a backlog: a press is an event for the applet
	 * and for whoever is blocked right now, not a replay for the next
	 * reader.  Drop the queue entry; the applet has it.
	 */
	if(site < P9_MAXCONN)
		srv.clicks[site] = 0;
	clickpending = 1;
	draw_press(1);
}

void
p9_net_init(void)
{
	p9_server_init(&srv);
	p9_clickhook = clickhook;
	clickpending = 0;
}

int
p9_net_conn(int id)
{
	Net *nt;

	if(id < 0 || id >= P9_MAXCONN)
		return -1;
	if(net[id].used)
		p9_net_close(id);
	nt = &net[id];
	memset(nt, 0, sizeof *nt);
	nt->chan.read = netread;
	nt->chan.write = netwrite;
	nt->chan.aux = nt;
	if(p9_addconn(&srv, &nt->conn, &nt->chan, id) < 0)
		return -1;
	nt->used = 1;
	return 0;
}

void
p9_net_close(int id)
{
	Net *nt;
	int i;

	if(id < 0 || id >= P9_MAXCONN)
		return;
	nt = &net[id];
	for(i = 0; i < srv.nconn; i++)
		if(srv.conns[i] == &nt->conn){
			srv.conns[i] = srv.conns[--srv.nconn];
			srv.conns[srv.nconn] = nil;
			break;
		}
	nt->used = 0;
	nt->inlen = 0;
	nt->outlen = 0;
}

unsigned char*
p9_net_scratch(void)
{
	return scratch;
}

int
p9_net_feed(int id, long n)
{
	Net *nt;

	if(id < 0 || id >= P9_MAXCONN)
		return -1;
	nt = &net[id];
	if(!nt->used)
		return -1;
	if(n < 0 || nt->inlen + n > (long)sizeof nt->in)
		return -1;
	memmove(nt->in+nt->inlen, scratch, n);
	nt->inlen += n;
	return 0;
}

/*
 * Serve one complete message, if any connection has one.  Returns 1
 * when something was done, so the host can call us until we are idle.
 */
int
p9_net_step(void)
{
	Net *nt;
	uint32_t len;
	long frame;
	int i, r;

	for(i = 0; i < P9_MAXCONN; i++){
		nt = &net[i];
		if(!nt->used || nt->inlen < 4)
			continue;
		len = le32(nt->in);
		if(len < 7 || len > P9_MAXMSG){
			p9_net_close(i);
			return 1;
		}
		frame = (long)len;
		if(nt->inlen < frame)
			continue;
		/* p9_serve consumes the frame through netread. */
		r = p9_serve(&nt->conn);
		if(r < 0)
			p9_net_close(i);
		return 1;
	}
	return 0;
}

long
p9_net_out(int id, long max)
{
	Net *nt;
	long n;

	if(id < 0 || id >= P9_MAXCONN)
		return 0;
	nt = &net[id];
	if(nt->outlen <= 0)
		return 0;
	n = nt->outlen;
	if(n > max)
		n = max;
	memmove(scratch, nt->out, n);
	memmove(nt->out, nt->out+n, nt->outlen-n);
	nt->outlen -= n;
	return n;
}

int
p9_net_clickpending(void)
{
	return clickpending;
}

int
p9_net_takeclick(void)
{
	if(!clickpending)
		return 0;
	clickpending = 0;
	return 1;
}

void
p9_net_click(void)
{
	p9_wake(&srv, 0);
}
