/*
 * Coverage-guided native loader fuzzer (libFuzzer entry point).
 *
 * The harness parses the same disvm_fuzz_parse() surface as the wasm loader
 * fuzzer, but with ASan/UBSan and SanitizerCoverage feedback.  One process
 * can parse many images because parsemod/unload leave the VM reusable; the
 * wasm fuzzer uses the same repeated-parse model.
 */
#include <u.h>
#include <kern.h>
#include <libc.h>

extern int disvm_fuzz_parse(int);
extern int disvm_fuzz_buffer(void);
extern int disvm_fuzz_capacity(void);

int
LLVMFuzzerTestOneInput(const uchar *data, ulong size)
{
	uchar *buf;

	if(size > (ulong)disvm_fuzz_capacity())
		return 0;
	buf = (uchar*)(ulong)disvm_fuzz_buffer();
	memmove(buf, (void*)data, size);
	(void)disvm_fuzz_parse((int)size);
	return 0;
}
