/*
 * The wasm kernel.  P0 owns the proc table and the run-token policy;
 * the worker owns the token store and the SAB transport.
 *
 * A syscall's payload has already been copied into kbuf by the worker;
 * the kernel never holds a pointer into a proc's linear memory.
 */
#include "abi.h"

typedef unsigned int u32;
typedef unsigned char uchar;

#define nil ((void*)0)

typedef struct Proc Proc;
struct Proc
{
	int	id;
	int	state;
	int	exitcode;
};

static Proc	procs[KMAXPROC];
static int	nproc;
static int	last;
static uchar	kbuf[KBUFSZ];

extern void	host_console(void*, int);
extern u32	host_now(void);
extern void	host_panic(char*, int);

static Proc*
find(int id)
{
	int i;

	for(i = 0; i < nproc; i++)
		if(procs[i].id == id)
			return &procs[i];
	return nil;
}

void
kernel_init(void)
{
	int i;

	nproc = 0;
	last = -1;
	for(i = 0; i < KMAXPROC; i++){
		procs[i].id = -1;
		procs[i].state = Pinit;
		procs[i].exitcode = 0;
	}
}

int
kernel_addproc(int id)
{
	Proc *p;

	if(id < 0 || id >= KMAXPROC || nproc >= KMAXPROC)
		return -1;
	p = &procs[nproc++];
	p->id = id;
	p->state = Prun;
	p->exitcode = 0;
	return 0;
}

int
kernel_nproc(void)
{
	return nproc;
}

int
kernel_state(int id)
{
	Proc *p;

	p = find(id);
	if(p == nil)
		return -1;
	return p->state;
}

int
kernel_exitcode(int id)
{
	Proc *p;

	p = find(id);
	if(p == nil)
		return -1;
	return p->exitcode;
}

/* Round-robin over runnable procs.  -1 means nothing to run. */
int
kernel_tick(void)
{
	int i, n, j;

	n = nproc;
	if(n == 0)
		return -1;
	for(i = 1; i <= n; i++){
		j = (last + i) % n;
		if(procs[j].state == Prun){
			last = j;
			return procs[j].id;
		}
	}
	return -1;
}

/*
 * The worker has copied the payload into kbuf and passes its length.
 * Return value is the syscall result; the worker writes it to res.
 */
int
kernel_syscall(int id, int op, int len)
{
	Proc *p;

	p = find(id);
	if(p == nil)
		return -1;
	if(len < 0)
		len = 0;
	if(len > KBUFSZ)
		len = KBUFSZ;

	switch(op){
	case KOP_PRINT:
		host_console(kbuf, len);
		return len;
	case KOP_EXIT:
		p->state = Pdead;
		p->exitcode = len;
		return 0;
	case KOP_YIELD:
		p->state = Prun;
		return 0;
	case KOP_TIME:
		return (int)host_now();
	}
	return -1;
}

uchar*
kernel_buf(void)
{
	return kbuf;
}
