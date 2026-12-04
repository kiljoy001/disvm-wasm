/*
 * The __c_longjmp WebAssembly exception tag used by the SjLj runtime.
 * LLVM numbers it 1 (0 is the C++ exception tag).
 */
.globl __c_longjmp
.tagtype __c_longjmp i32
__c_longjmp:
