/*
 * clone for LKL-on-wasm processes. A wasm thread can't return from a syscall
 * on a new stack, so for a CLONE_VM child (a thread, vfork's child) we leave
 * what it should run at the top of its new stack and pass that as the new
 * stack pointer; the host starts the child at __wasm_clone_start (below and
 * wasm_thread.s) on the same instance, which sets the stack and thread
 * pointers and runs it. Without CLONE_VM (fork), the host copies the
 * process instead, and clone returns 0 in the copy.
 */
#define _GNU_SOURCE
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include "pthread_impl.h"
#include "syscall.h"

struct clone_start {
	int (*func)(void *);
	void *arg;
	void *tls;
	int flags;
};

int __clone(int (*func)(void *), void *stack, int flags, void *arg, ...)
{
	struct clone_start *s;
	pid_t *ptid = 0, *ctid = 0;
	void *tls = 0;
	va_list ap;

	/* callers pass these only with the flags that use them */
	va_start(ap, arg);
	if (flags & (CLONE_PARENT_SETTID | CLONE_SETTLS | CLONE_CHILD_SETTID | CLONE_CHILD_CLEARTID)) {
		ptid = va_arg(ap, pid_t *);
		tls = va_arg(ap, void *);
		ctid = va_arg(ap, pid_t *);
	}
	va_end(ap);

	/*
	 * the generic order (LKL has no CLONE_BACKWARDS*): tls last. Without
	 * CLONE_VM the child is a copy, on a copy of our stack (not the one
	 * given): there, clone returns 0, and the child runs func, as natively.
	 */
	if (!(flags & CLONE_VM)) {
		long ret = __syscall(SYS_clone, flags, stack, ptid, ctid, tls);

		if (ret)
			return ret;
		ret = func(arg);
		for (;;)
			__syscall(SYS_exit, ret);
	}
	s = (void *)(((uintptr_t)stack - sizeof *s) & -16);
	s->func = func;
	s->arg = arg;
	s->tls = tls;
	s->flags = flags;
	/* the child's stack pointer is s: its frames go below its start block */
	return __syscall(SYS_clone, flags, s, ptid, ctid, tls);
}

hidden void __wasm_enter_thread(uintptr_t tp);

/* from __wasm_clone_start, on the child's stack */
hidden _Noreturn void __wasm_clone_main(struct clone_start *s)
{
	/* (without CLONE_SETTLS, vfork's child: the parent's thread) */
	if (s->flags & CLONE_SETTLS)
		__wasm_enter_thread((uintptr_t)s->tls);
	int ret = s->func(s->arg);
	for (;;)
		__syscall(SYS_exit, ret);
}
