/*
 * Cancellable syscalls. Signals reach wasm code only around syscalls, so a
 * cancel is acted on before the syscall starts, or, when it comes during the
 * syscall, by cancel_handler (pthread_cancel.c) moving the "program counter"
 * the kernel was given (see __wasm_syscall_cp) to __cp_cancel: the kernel
 * then ends the syscall with -EINTR, which __syscall_cp_c turns into the
 * cancel.
 */
#define _GNU_SOURCE
#include <signal.h>
#include <stddef.h>
#include "pthread_impl.h"
#include "syscall.h"

/* where the host (host/lkl_host.c) puts these in a handler's ucontext */
_Static_assert(offsetof(ucontext_t, uc_sigmask) == 20, "UCONTEXT_MASK");
_Static_assert(offsetof(ucontext_t, uc_mcontext.MC_PC) == 160, "UCONTEXT_PC");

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
