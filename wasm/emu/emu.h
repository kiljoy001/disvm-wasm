/*
 * Machine-specific declarations for emu on wasm32.
 *
 * The FPU state is not addressable from WebAssembly, so FPsave and
 * FPrestore are no-ops and the block exists only to keep the struct
 * layout the interpreter allocates.  osjmpbuf is the WebAssembly SjLj
 * buffer; ossetjmp/oslongjmp call the compiler's setjmp/longjmp, which
 * the wasm pass lowers to the exception tag in tag.S and the runtime
 * in rt.c.
 */
extern	Proc**	Xup;
#define	up	(*Xup)

typedef	struct	FPU	FPU;

struct FPU
{
	ulong	fpsr;
	ulong	fpcr;
};

typedef jmp_buf osjmpbuf;
#define	ossetjmp(buf)	setjmp(buf)
