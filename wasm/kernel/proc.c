/*
 * P0 proc module.  This is the shape the DisVM will take: a private
 * linear memory, three host imports, and a run token it must hold
 * before it executes.
 *
 * The low byte of the argument is the proc id; the next byte is a test
 * mode so the break tests can exercise traps, hangs and bad buffers
 * without another module.
 */
#include "abi.h"

enum {
	Mnormal = 0,
	mhang,
	mtrap,
	mbig,
	mexit42,
	mnoyield,
	mzero,
	mbadptr,
};

extern int	host_syscall(int, int, int, int, int);
extern void	host_yield(void);
extern void	host_exit(int);

static char	msg[] = "proc _: hello\n";
static char	big[70000];

static void
setid(int id)
{
	if(id >= 0 && id <= 9)
		msg[5] = '0' + id;
}

void
proc_main(int arg)
{
	int id, mode, i;
	volatile int spin;

	id = arg & 0xff;
	mode = (arg >> 8) & 0xff;
	setid(id);

	switch(mode){
	case mhang:
		for(spin = 0;; spin++)
			;
	case mtrap:
		*(volatile int*)0x7ffffff0 = 1;
		break;
	case mbig:
		for(i = 0; i < (int)sizeof big; i++)
			big[i] = 'A';
		host_syscall(KOP_PRINT, (int)big, sizeof big, 0, 0);
		break;
	case mexit42:
		host_exit(42);
	case mnoyield:
		for(i = 0; i < 1000; i++)
			host_syscall(KOP_PRINT, (int)msg, sizeof msg - 1, 0, 0);
		break;
	case mzero:
		host_syscall(KOP_PRINT, (int)msg, 0, 0, 0);
		break;
	case mbadptr:
		host_syscall(KOP_PRINT, -1, 16, 0, 0);
		break;
	}

	for(i = 0; i < 3; i++){
		host_syscall(KOP_PRINT, (int)msg, sizeof msg - 1, 0, 0);
		host_yield();
	}
	host_exit(0);
}
