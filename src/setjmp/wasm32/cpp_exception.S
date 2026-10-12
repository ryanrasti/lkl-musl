/*
 * C++'s exception tag, for every module of a process to throw and catch
 * with (as setjmp's, wasm_longjmp.S): in libc.so, since libunwind is linked
 * into each module (its landing pad context is thread-local, and wasm
 * modules can't reach each other's). In static links wasm-ld defines it.
 */
#ifdef LKL_WASM_SHARED
	.tagtype __cpp_exception i32
	.globl __cpp_exception
__cpp_exception:
#endif
