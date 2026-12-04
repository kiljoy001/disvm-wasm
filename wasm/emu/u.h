/*
 * Machine types for the WebAssembly (wasm32) runner.
 *
 * wasm32 is a 32-bit host: long and pointers are four bytes, which is
 * exactly the width Dis says a word has, so the 32-bit interpreter
 * sources compile unchanged and no canonical-reference conversion is
 * needed.  Only the error-jump type is different: wasm has no
 * setjmp/longjmp registers, so jmp_buf is the first six words the
 * WebAssembly SjLj ABI reserves (see rt.c).
 */
#ifndef WASM_U_H
#define WASM_U_H

#define nil		((void*)0)
#define USED(x)	if(x){}
#define SET(x)

typedef unsigned short	ushort;
typedef unsigned char	uchar;
typedef unsigned long	ulong;
typedef unsigned int	uint;
typedef signed char	schar;
typedef long long	vlong;
typedef unsigned long long uvlong;
typedef unsigned long	uintptr;
typedef long		intptr;
typedef unsigned int	Rune;

typedef unsigned char	u8int;
typedef unsigned short	u16int;
typedef unsigned int	u32int;
typedef unsigned long long u64int;

typedef union FPdbleword FPdbleword;
union FPdbleword
{
	double	x;
	struct {		/* little endian */
		uint	lo;
		uint	hi;
	};
};

/* WebAssembly SjLj: the runtime stores {id, label, arg} in the buffer.
 * The ABI reserves six word-sized slots; sixteen leaves room. */
typedef unsigned int	jmp_buf[16];
#define	JMPBUFSP	0
#define	JMPBUFPC	1
#define	JMPBUFDPC	0

typedef unsigned int	mpdigit;	/* for include/mp.h */

typedef __builtin_va_list va_list;
#define	va_start(v,l)	__builtin_va_start(v,l)
#define	va_end(v)	__builtin_va_end(v)
#define	va_arg(v,l)	__builtin_va_arg(v,l)
#define	va_copy(d,s)	__builtin_va_copy(d,s)

/* FCR/FSR names, unused on wasm but named by the interpreter headers. */
#define	FPINEX	(1<<5)
#define	FPUNFL	((1<<4)|(1<<1))
#define	FPOVFL	(1<<3)
#define	FPZDIV	(1<<2)
#define	FPINVAL	(1<<0)
#define	FPRNR	(0<<10)
#define	FPRZ	(3<<10)
#define	FPRPINF	(2<<10)
#define	FPRNINF	(1<<10)
#define	FPRMASK	(3<<10)
#define	FPPEXT	(3<<8)
#define	FPPSGL	(0<<8)
#define	FPPDBL	(2<<8)
#define	FPPMASK	(3<<8)

#define	FPAINEX	FPINEX
#define	FPAOVFL	FPOVFL
#define	FPAUNFL	FPUNFL
#define	FPAZDIV	FPZDIV
#define	FPAINVAL	FPINVAL

#endif
