/*
 * Kernel/proc ABI for the wasm instance-per-proc build.
 *
 * The kernel and a proc never share linear memory.  Arguments and
 * results cross in the per-proc shm SAB; the kernel copies them into
 * its own buffer before acting.
 */
#ifndef KABI_H
#define KABI_H

#define KMAXPROC	8
#define KBUFSZ		65536

enum {
	KOP_PRINT = 1,	/* buf, len */
	KOP_EXIT,	/* code */
	KOP_YIELD,
	KOP_TIME,
};

enum {
	Pinit = 0,
	Prun,
	Pblock,
	Pdead,
};

#endif
