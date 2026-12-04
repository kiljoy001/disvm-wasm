/*
 * C setjmp/longjmp for wasm, the runtime side of the WebAssembly
 * exception-handling SjLj convention.
 *
 * LLVM (with -mllvm -wasm-enable-sjlj) rewrites functions that call
 * setjmp and may longjmp into try_table/catch code and calls these
 * three functions.  The jmp_buf's first words hold the invocation id
 * and label; the thrown exception carries a pointer to the longjmp
 * argument.  tag.S defines the __c_longjmp tag.
 *
 * This is the same ABI wasi-libc's rt.c implements.
 */
#include <u.h>

void	__wasm_setjmp(void*, uint, void*);
uint	__wasm_setjmp_test(void*, void*);
void	__wasm_longjmp(void*, int);

struct jmp_buf_impl {
	void	*fid;
	uint	label;
	struct {
		void	*env;
		int	val;
	} arg;
};

void
__wasm_setjmp(void *env, uint label, void *fid)
{
	struct jmp_buf_impl *jb;

	jb = env;
	if(label == 0 || fid == nil)
		__builtin_trap();
	jb->fid = fid;
	jb->label = label;
}

uint
__wasm_setjmp_test(void *env, void *fid)
{
	struct jmp_buf_impl *jb;

	jb = env;
	if(jb->label == 0 || fid == nil)
		__builtin_trap();
	if(jb->fid == fid)
		return jb->label;
	return 0;
}

void
__wasm_longjmp(void *env, int val)
{
	struct jmp_buf_impl *jb;
	struct jmp_buf_impl *arg;

	jb = env;
	if(val == 0)
		val = 1;
	jb->arg.env = env;
	jb->arg.val = val;
	arg = jb;
	__builtin_wasm_throw(1, &arg->arg);
}
