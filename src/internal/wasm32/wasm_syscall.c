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

__attribute__((import_module("lkl"), import_name("syscall")))
long __lkl_syscall(long n, long a, long b, long c, long d, long e, long f);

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
