/*
 * Cancellable syscalls. Signals reach wasm code only around syscalls, so a
 * cancel is acted on before the syscall starts, or, when it comes during the
 * syscall, by cancel_handler (pthread_cancel.c) moving the "program counter"
 * the kernel was given (see __wasm_syscall_cp) to __cp_cancel: the kernel
 * then ends the syscall with -EINTR, which __syscall_cp_c turns into the
 * cancel.
 */
#include "pthread_impl.h"
#include "syscall.h"

hidden long __cancel(void);
hidden long __wasm_syscall_cp(long, long, long, long, long, long, long);

hidden long __syscall_cp_asm(volatile int *cancel, syscall_arg_t nr,
			     syscall_arg_t u, syscall_arg_t v, syscall_arg_t w,
			     syscall_arg_t x, syscall_arg_t y, syscall_arg_t z)
{
	if (*cancel)
		return __cancel();
	return __wasm_syscall_cp(nr, u, v, w, x, y, z);
}
