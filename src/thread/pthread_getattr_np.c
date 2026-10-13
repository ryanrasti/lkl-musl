#define _GNU_SOURCE
#include "pthread_impl.h"
#include "libc.h"
#include <sys/mman.h>

int pthread_getattr_np(pthread_t t, pthread_attr_t *a)
{
	*a = (pthread_attr_t){0};
	a->_a_detach = t->detach_state>=DT_DETACHED;
	a->_a_guardsize = t->guard_size;
	if (t->stack) {
		a->_a_stackaddr = (uintptr_t)t->stack;
		a->_a_stacksize = t->stack_size;
	} else {
#ifdef __wasm__
		/*
		 * wasm32: the main thread's stack is 1 MiB (the linker's
		 * -z stack-size for static programs, the host's for dynamic
		 * ones) below where it started. Probing for its end with
		 * mremap, as below, never ends here: our mremap fails with
		 * ENOMEM at every address.
		 */
		extern hidden uintptr_t __wasm_main_stack_top;
		a->_a_stackaddr = __wasm_main_stack_top;
		a->_a_stacksize = 1 << 20;
		return 0;
#endif
		char *p = (void *)libc.auxv;
		size_t l = PAGE_SIZE;
		p += -(uintptr_t)p & PAGE_SIZE-1;
		a->_a_stackaddr = (uintptr_t)p;
		while (mremap(p-l-PAGE_SIZE, PAGE_SIZE, 2*PAGE_SIZE, 0)==MAP_FAILED && errno==ENOMEM)
			l += PAGE_SIZE;
		a->_a_stacksize = l;
	}
	return 0;
}
