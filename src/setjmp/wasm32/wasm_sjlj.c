/*
 * Runtime for LLVM's lowering of setjmp/longjmp to wasm exceptions
 * (-mllvm -wasm-enable-sjlj), same layout as wasi-libc. Programs and libc
 * are compiled with that flag; calls to setjmp/longjmp become calls to these.
 */
#include <stdint.h>

struct jmp_buf_impl {
	void *func_invocation_id;
	uint32_t label;
	struct {
		void *env;
		int val;
	} arg;
};

void __wasm_setjmp(void *env, uint32_t label, void *func_invocation_id)
{
	struct jmp_buf_impl *jb = env;

	jb->func_invocation_id = func_invocation_id;
	jb->label = label;
}

uint32_t __wasm_setjmp_test(void *env, void *func_invocation_id)
{
	struct jmp_buf_impl *jb = env;

	return jb->func_invocation_id == func_invocation_id ? jb->label : 0;
}
