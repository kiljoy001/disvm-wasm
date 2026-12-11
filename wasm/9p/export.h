#ifndef P9_EXPORT_H
#define P9_EXPORT_H

/*
 * The net transport.  The host owns sockets; this side owns the 9P
 * protocol and the exported tree.  All of it is called from the wasm
 * host, either at startup (p9_net_init) or from inside the event wait
 * (p9_net_step), so the VM stays blocked on input while serving 9P.
 */

void		p9_net_init(void);
int		p9_net_conn(int id);
unsigned char*	p9_net_scratch(void);
int		p9_net_feed(int id, long n);
int		p9_net_step(void);
long		p9_net_out(int id, long max);
void		p9_net_close(int id);

/* A 9P write to /inc/event becomes a click on the drawn UI. */
int		p9_net_takeclick(void);
int		p9_net_clickpending(void);
/* A click on the drawn UI wakes a peer blocked reading /inc/event. */
void		p9_net_click(void);

#endif
