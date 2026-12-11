/*
 * A small 9P2000 server for the backplane.  The wire codec is libixp's
 * message.c/convert.c; the connection loop, fid table, pending reads and
 * tree are here.
 *
 * A handler never blocks.  A blocking read becomes a pending tag; a
 * later write completes it and the reply may go out of order.  That is
 * the concurrent tag mux.
 */
#ifndef P9_H
#define P9_H

#include "ixp.h"

typedef unsigned char uchar;

#ifndef nil
#define nil ((void*)0)
#endif
#ifndef USED
#define USED(x) ((void)(x))
#endif

#define P9_MAXMSG	8192
#define P9_MAXFID	64
#define P9_MAXPEND	64
#define P9_MAXCONN	8

typedef struct P9Chan	P9Chan;
typedef struct P9Conn	P9Conn;
typedef struct P9Server	P9Server;
typedef struct P9Node	P9Node;
typedef struct P9Fid	P9Fid;
typedef struct P9Pending	P9Pending;

struct P9Chan {
	long	(*read)(P9Chan*, void*, long);
	long	(*write)(P9Chan*, const void*, long);
	void	*aux;
};

struct P9Fid {
	uint32_t	fid;
	P9Node		*node;
	uint8_t		open;
	uint8_t		mode;
};

struct P9Pending {
	uint16_t	tag;
	uint32_t	fid;
	uint64_t	off;
	uint32_t	count;
	uint8_t		used;
	uint8_t		flushed;
};

struct P9Node {
	const char	*name;
	uint32_t	qid;
	uint32_t	mode;		/* P9_DMDIR for directories */
	uint8_t		kind;		/* P9K* */
	P9Node		*parent;
	P9Node		**kids;
	int		nkids;
	long		(*read)(P9Conn*, P9Node*, uchar*, long, uint64_t);
	long		(*write)(P9Conn*, P9Node*, const uchar*, long, uint64_t);
	void		*aux;
	uint64_t	length;		/* reported by stat */
};

enum {
	P9KFILE = 0,
	P9KDIR,
	P9KBUTTON,	/* read blocks for a click, write is a click */
};

struct P9Conn {
	P9Chan		*chan;
	P9Server	*srv;
	uint32_t	who;
	uint32_t	msize;
	P9Fid		fids[P9_MAXFID];
	P9Pending	pend[P9_MAXPEND];
	uchar		in[P9_MAXMSG + 4];
	uchar		out[P9_MAXMSG + 4];
	uchar		data[P9_MAXMSG];
};

struct P9Server {
	P9Node		*root;
	P9Conn		*conns[P9_MAXCONN];
	int		nconn;
	int		clicks[P9_MAXCONN];
};

void	p9_server_init(P9Server*);
int	p9_addconn(P9Server*, P9Conn*, P9Chan*, uint32_t);
int	p9_serve(P9Conn*);

/* Wake the first pending read of /site/<site>/button (the "click"). */
int	p9_wake(P9Server*, uint32_t site);

/*
 * Optional hook: called when a peer writes the button file.  The export
 * layer uses it to turn a 9P write into a click on the drawn UI.
 */
extern void	(*p9_clickhook)(uint32_t site);

/* Wire helpers. */
int	p9_recv(P9Chan*, IxpFcall*, uchar*, uint);
int	p9_send(P9Chan*, IxpFcall*, uchar*, uint);

/* Arena (wasm) / malloc (host). */
void	p9_arena_reset(void);

#endif
