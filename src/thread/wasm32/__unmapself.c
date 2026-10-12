/*
 * A detached thread exiting: generic musl switches to a static stack to
 * unmap its own; wasm can't switch stacks, and our munmap doesn't free
 * memory anyway (see wasm_syscall.c), so just end the thread.
 */
#include "pthread_impl.h"
#include "syscall.h"

void __unmapself(void *base, size_t size)
{
	(void)base, (void)size;
	for (;;)
		__syscall(SYS_exit, 0);
}
