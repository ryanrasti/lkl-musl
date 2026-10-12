/*
 * A process's memory is its own wasm memory, which only it and the
 * kernel's per-process copier can see. The kernel can't map pages into it,
 * so memory management calls are handled here, by growing the memory; the
 * rest go to the kernel (LKL).
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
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
/* ...and takes the blocks of a thread that is exiting, for later threads */
__attribute__((import_module("lkl"), import_name("tls_exit")))
void __lkl_tls_exit(uintptr_t tp);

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
static void shared_flush(void);

hidden long __wasm_syscall_cp(long n, long a, long b, long c, long d, long e,
			      long f)
{
	/* (ours, not the kernel's, though a cancellation point) */
	if (n == SYS_msync)
		return __wasm_syscall(n, a, b, c, d, e, f);
	/* the file's data includes what shared mappings changed */
	if (n == SYS_fsync || n == SYS_fdatasync)
		shared_flush();
	return __lkl_syscall_pc((uintptr_t)__cp_begin, n, a, b, c, d, e, f);
}

#define WASM_PAGE 65536
#define MMAP_ALIGN 4096

/*
 * mmap: munmapped ranges first (first fit; thread stacks, malloc's big
 * chunks), on a list kept in the ranges themselves, else a bump allocator
 * over memory.grow. Ranges aren't merged. Threads switch only at syscalls,
 * so none runs in here meanwhile.
 */
struct free_range {
	struct free_range *next;
	size_t len;
};
static struct free_range *free_ranges;
static uintptr_t mm_cur, mm_end;

static uintptr_t mm_reuse(size_t len)
{
	struct free_range **p, *r;
	uintptr_t a;

	for (p = &free_ranges; (r = *p); p = &r->next) {
		if (r->len < len)
			continue;
		if (r->len == len) {
			*p = r->next;
			a = (uintptr_t)r;
		} else {
			/* the top of it; the rest stays listed where it is */
			r->len -= len;
			a = (uintptr_t)r + r->len;
		}
		memset((void *)a, 0, len);	/* as fresh memory is */
		return a;
	}
	return 0;
}

static void mm_free(uintptr_t addr, size_t len)
{
	struct free_range *r = (void *)addr;

	len = (len + MMAP_ALIGN - 1) & -MMAP_ALIGN;
	if (!len || addr % MMAP_ALIGN)
		return;
	r->len = len;
	r->next = free_ranges;
	free_ranges = r;
}

static long mm_alloc(size_t len)
{
	uintptr_t p;

	len = (len + MMAP_ALIGN - 1) & -MMAP_ALIGN;
	if ((p = mm_reuse(len)))
		return p;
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

/*
 * Writable shared file mappings: the kernel can't map the file's pages into
 * our memory, so these are copies too, written back to the file (up to its
 * size) by msync, munmap, fsync, exec and exit. Other processes, and the
 * file's readers, see the writes only then; and two mappings of the same
 * file don't see each other's. Only the bytes that changed since the copy
 * was read (or last written back) are written, as only those would have
 * reached the file natively: what others wrote meanwhile stays.
 */
struct shared_map {
	uintptr_t addr;
	size_t len;		/* 0: a free slot; 1: being set up */
	off_t off;
	int fd;			/* ours (a dup), for writing back */
	unsigned char *snap;	/* the file's bytes as last read or written */
	uintptr_t snap_base;	/* ...in this allocation (0: none yet) */
	size_t snap_len;
};
static struct shared_map shared_maps[64];

static void shared_drop(struct shared_map *m)
{
	int fd = m->fd;

	if (m->snap_base)
		mm_free(m->snap_base, m->snap_len);
	m->snap_base = 0;
	/* free before the syscall, where other threads run */
	m->len = 0;
	__lkl_syscall(SYS_close, fd, 0, 0, 0, 0, 0);
}

/* write the changed bytes of [addr, addr+len) of mapping m back to its file */
static long shared_write_back(struct shared_map *m, uintptr_t addr, size_t len)
{
	uintptr_t end = addr + len;
	unsigned char *p, *q, *snap;
	struct stat st;
	off_t off;
	long n;

	if (addr < m->addr)
		addr = m->addr;
	if (end > m->addr + m->len)
		end = m->addr + m->len;
	off = m->off + (addr - m->addr);
	/* as natively, nothing past the file's end reaches it */
	if (fstat(m->fd, &st))
		return -errno;
	if (off >= st.st_size || addr >= end)
		return 0;
	if (end - addr > st.st_size - off)
		end = addr + (st.st_size - off);
	snap = m->snap + (addr - m->addr);
	for (p = (void *)addr; p < (unsigned char *)end; p = q) {
		/* a run of changed bytes: from the first differing to the next equal */
		while (p < (unsigned char *)end && *p == *snap)
			p++, snap++;
		for (q = p; q < (unsigned char *)end && *q != snap[q - p]; q++)
			;
		if (q == p)
			break;
		n = __lkl_syscall(SYS_pwrite64, m->fd, (long)p, q - p,
				  __SYSCALL_LL_E((long long)(m->off + ((uintptr_t)p - m->addr))), 0);
		if (n < 0)
			return n;
		memcpy(snap, p, q - p);
		snap += q - p;
	}
	return 0;
}

/* msync and munmap: write back the shared mappings in [addr, addr+len) */
static long shared_sync(uintptr_t addr, size_t len, int unmap)
{
	uintptr_t end = addr + len;
	long ret = 0, r;

	for (int i = 0; i < sizeof shared_maps / sizeof *shared_maps; i++) {
		struct shared_map *m = &shared_maps[i];

		if (m->len <= 1 || m->addr + m->len <= addr || end <= m->addr)
			continue;
		r = shared_write_back(m, addr, len);
		if (r && !ret)
			ret = r;
		if (!unmap)
			continue;
		if (addr <= m->addr && m->addr + m->len <= end) {
			shared_drop(m);
		} else if (addr <= m->addr) {
			/* its start unmapped: what's left is the rest */
			size_t cut = end - m->addr;
			m->addr += cut, m->off += cut, m->snap += cut, m->len -= cut;
		} else if (m->addr + m->len <= end) {
			m->len = addr - m->addr;	/* its end unmapped */
		}
		/* (a hole in the middle leaves it all mapped) */
	}
	return ret;
}

/* everything: before exec and exit, and on fsync and sync */
static void shared_flush(void)
{
	shared_sync(0, UINTPTR_MAX, 0);
}

static long wasm_mmap(long addr, long len, long prot, long flags, long fd,
		      long pgoff)
{
	struct shared_map *m = 0;
	long p, n;
	int i;

	if (flags & MAP_FIXED)
		return -ENOMEM;
	if (!(flags & MAP_ANONYMOUS) && (flags & MAP_SHARED) && (prot & PROT_WRITE)) {
		for (i = 0; i < sizeof shared_maps / sizeof *shared_maps; i++)
			if (!shared_maps[i].len)
				break;
		if (i == sizeof shared_maps / sizeof *shared_maps)
			return -ENOMEM;
		m = &shared_maps[i];
		/* claimed before the syscalls below, where other threads run */
		m->len = 1;
		m->snap_base = 0;
		n = __lkl_syscall(SYS_fcntl, fd, F_DUPFD_CLOEXEC, 0, 0, 0, 0);
		if (n < 0) {
			m->len = 0;
			return n;
		}
		m->fd = n;
		m->off = (off_t)pgoff * 4096;
	}
	p = mm_alloc(len);
	if (p < 0 || (flags & MAP_ANONYMOUS)) {
		if (m)
			shared_drop(m);
		return p;	/* zeroed */
	}
	/* a file mapping: a copy of the file's contents */
	n = __lkl_syscall(SYS_pread64, fd, p, len,
			  __SYSCALL_LL_E((long long)pgoff * 4096), 0);
	if (m && n < 0)
		shared_drop(m);
	else if (m) {
		long snap = mm_alloc(len);

		if (snap < 0) {
			shared_drop(m);
			return snap;
		}
		memcpy((void *)snap, (void *)p, len);
		m->snap = (void *)snap;
		m->snap_base = snap;
		m->snap_len = len;
		m->addr = p;
		m->len = len;
	}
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
	if (p >= 0) {
		memcpy((void *)p, (void *)old, old_len);
		/* a shared file mapping moves with its copy */
		for (int i = 0; i < sizeof shared_maps / sizeof *shared_maps; i++)
			if (shared_maps[i].len > 1 && shared_maps[i].addr == old) {
				struct shared_map *m = &shared_maps[i];
				long snap = mm_alloc(new_len);

				m->addr = p;
				if (snap < 0)
					continue;	/* (the growth isn't written back) */
				/* the file's bytes past the old end, as natively mapped */
				__lkl_syscall(SYS_pread64, m->fd, p + m->len, new_len - m->len,
					      __SYSCALL_LL_E((long long)(m->off + m->len)), 0);
				memcpy((void *)snap, m->snap, m->len);
				memcpy((void *)(snap + m->len), (void *)(p + m->len), new_len - m->len);
				mm_free(m->snap_base, m->snap_len);
				m->snap = (void *)snap;
				m->snap_base = snap;
				m->snap_len = new_len;
				m->len = new_len;
			}
		mm_free(old, old_len);
	}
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
		/* (written back before the range is reused) */
		shared_sync(a, b, 1);
		mm_free(a, b);
		return 0;
	case SYS_msync:
		return shared_sync(a, b, 0);
	case SYS_exit:
		/* the thread's thread-local storage goes (another may get its tp) */
		__lkl_tls_exit(__wasm_tp);
		tls_owner = 0;
		return __lkl_syscall(n, a, b, c, d, e, f);
	case SYS_mprotect:
	case SYS_madvise:
		return 0;
	/* as natively, a process's mapped changes outlive it */
	case SYS_exit_group:
	case SYS_execve:
	case SYS_execveat:
	case SYS_sync:
	case SYS_syncfs:
		shared_flush();
		return __lkl_syscall(n, a, b, c, d, e, f);
	default:
		return __lkl_syscall(n, a, b, c, d, e, f);
	}
}
