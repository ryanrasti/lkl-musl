/*
 * A process's memory is its own wasm memory, which only it and the
 * kernel's per-process copier can see. The kernel can't map pages into it,
 * so memory management calls are handled here, by growing the memory; the
 * rest go to the kernel (LKL).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include "syscall.h"

/*
 * the kernel: a syscall, telling it this thread's stack and thread pointers,
 * and a "program counter" for signal handlers' ucontext (see __wasm_syscall_cp)
 */
__attribute__((import_module("lkl"), import_name("syscall_regs")))
long __lkl_syscall_regs(long n, long a, long b, long c, long d, long e, long f,
			uintptr_t sp, uintptr_t tp, uintptr_t pc);

uintptr_t __wasm_get_sp(void);
void __wasm_set_sp(uintptr_t);
extern uintptr_t __wasm_tp;

/*
 * thread-local storage (-pthread builds): each module's __tls_base, which
 * the loader points at a thread's blocks (making them the first time)
 */
__attribute__((import_module("lkl"), import_name("tls_switch")))
void __lkl_tls_switch(uintptr_t tp);

/* the thread whose thread-local storage is current */
static uintptr_t tls_owner;

/* code is about to run on the thread with thread pointer tp */
hidden void __wasm_enter_thread(uintptr_t tp)
{
	__wasm_tp = tp;
	if (tp != tls_owner) {
		tls_owner = tp;
		__lkl_tls_switch(tp);
	}
}

/*
 * Threads (CLONE_VM) share the instance's one __stack_pointer, our thread
 * pointer and the modules' __tls_base, and run while this one is in the
 * kernel: get ours back before returning to code that relies on them.
 * (Signal handlers, which run during the syscall, get them from the kernel.)
 */
static long __lkl_syscall_pc(uintptr_t pc, long n, long a, long b, long c,
			     long d, long e, long f)
{
	uintptr_t sp = __wasm_get_sp(), tp = __wasm_tp;
	long ret = __lkl_syscall_regs(n, a, b, c, d, e, f, sp, tp, pc);

	__wasm_set_sp(sp);
	__wasm_enter_thread(tp);
	return ret;
}

static long __lkl_syscall(long n, long a, long b, long c, long d, long e, long f)
{
	return __lkl_syscall_pc(0, n, a, b, c, d, e, f);
}

/*
 * a cancellable syscall (always one for the kernel): cancel_handler sees
 * pc as within __cp_begin..__cp_end, and moves it to __cp_cancel, which
 * makes the kernel end the syscall with -EINTR (see syscall_cp.c)
 */
extern hidden const char __cp_begin[1];
hidden long __wasm_syscall_cp(long n, long a, long b, long c, long d, long e,
			      long f)
{
	return __lkl_syscall_pc((uintptr_t)__cp_begin, n, a, b, c, d, e, f);
}

#define WASM_PAGE 65536
#define MMAP_ALIGN 4096

/* bump allocator for mmap; munmapped ranges are not reused yet */
static uintptr_t mm_cur, mm_end;

static long mm_alloc(size_t len)
{
	uintptr_t p;

	len = (len + MMAP_ALIGN - 1) & -MMAP_ALIGN;
	if (mm_end - mm_cur < len) {
		size_t pages = (len + WASM_PAGE - 1) / WASM_PAGE;
		size_t old = __builtin_wasm_memory_grow(0, pages);

		if (old == (size_t)-1)
			return -ENOMEM;
		if (old * WASM_PAGE != mm_end)
			mm_cur = old * WASM_PAGE;
		mm_end = (old + pages) * WASM_PAGE;
	}
	p = mm_cur;
	mm_cur += len;
	return p;
}

static long wasm_mmap(long addr, long len, long prot, long flags, long fd,
		      long pgoff)
{
	long p, n;

	if (flags & MAP_FIXED)
		return -ENOMEM;
	if (!(flags & MAP_ANONYMOUS) && (flags & MAP_SHARED) && (prot & PROT_WRITE))
		return -ENODEV;		/* no write-back to files */
	p = mm_alloc(len);
	if (p < 0 || (flags & MAP_ANONYMOUS))
		return p;	/* fresh memory from memory.grow is zeroed */
	/* private or read-only file mapping: a copy of the file's contents */
	n = __lkl_syscall(SYS_pread64, fd, p, len,
			  __SYSCALL_LL_E((long long)pgoff * 4096), 0);
	return n < 0 ? n : p;
}

static long wasm_mremap(long old, long old_len, long new_len, long flags)
{
	long p;

	if (new_len <= old_len)
		return old;
	if (!(flags & MREMAP_MAYMOVE))
		return -ENOMEM;
	p = mm_alloc(new_len);
	if (p >= 0)
		memcpy((void *)p, (void *)old, old_len);
	return p;
}

long __wasm_syscall(long n, long a, long b, long c, long d, long e, long f)
{
	switch (n) {
	case SYS_brk:
		return 0;	/* no brk: malloc falls back to mmap */
	case SYS_mmap2:
		return wasm_mmap(a, b, c, d, e, f);
	case SYS_mremap:
		return wasm_mremap(a, b, c, d);
	case SYS_munmap:
	case SYS_mprotect:
	case SYS_madvise:
		return 0;
	default:
		return __lkl_syscall(n, a, b, c, d, e, f);
	}
}
