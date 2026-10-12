/*
 * dlopen for processes in shared builds (LKL_WASM_SHARED): we read the
 * library file, the host's loader links it into the process (dyn.load), and
 * we run its constructors here. Static builds: unsupported, as generic musl.
 */
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "dynlink.h"

#ifdef LKL_WASM_SHARED
__attribute__((import_module("dyn"), import_name("load")))
int __dyn_load(const void *bytes, size_t len);
__attribute__((import_module("dyn"), import_name("next_ctor")))
void (*__dyn_next_ctor(void))(void);

void *dlopen(const char *file, int mode)
{
	struct stat st;
	char *bytes = 0;
	int fd, handle = 0;
	ssize_t n = 0;

	(void)mode;	/* always RTLD_NOW, RTLD_GLOBAL */
	if (!file) {
		__dl_seterr("dlopen: no handle for the program itself");
		return 0;
	}
	fd = open(file, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || fstat(fd, &st) < 0 || !(bytes = malloc(st.st_size + 1))) {
		__dl_seterr("Error loading shared library %s", file);
		goto out;
	}
	for (off_t off = 0; off < st.st_size; off += n)
		if ((n = read(fd, bytes + off, st.st_size - off)) <= 0) {
			__dl_seterr("Error reading shared library %s", file);
			goto out;
		}
	handle = __dyn_load(bytes, st.st_size);
	if (!handle) {
		__dl_seterr("Error linking shared library %s", file);
		goto out;
	}
	for (void (*ctor)(void); (ctor = __dyn_next_ctor()); )
		ctor();
out:
	free(bytes);
	if (fd >= 0)
		close(fd);
	return handle ? (void *)(long)handle : 0;
}
#else
static void *stub_dlopen(const char *file, int mode)
{
	__dl_seterr("Dynamic loading not supported");
	return 0;
}

weak_alias(stub_dlopen, dlopen);
#endif
