#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <string.h>
#include <time.h>

#include "../../../arch/x86_64/linux_syscall.h"

// --- errno support (glibc headers typically implement `errno` via __errno_location) ---
int* __errno_location(void) {
	static int e;
	return &e;
}

enum {
	__NR_read = 0,
	__NR_write = 1,
	__NR_open = 2,
	__NR_close = 3,
	__NR_lseek = 8,
	__NR_mmap = 9,
	__NR_munmap = 11,
	__NR_fstat = 5,
	__NR_writev = 20,
	__NR_pipe = 22,
	__NR_fork = 57,
	__NR_exit = 60,
	__NR_wait4 = 61,
	__NR_clock_gettime = 228,
	__NR_openat = 257,
};

static inline long sys_read(long fd, void* buf, unsigned long len) { return sys_call3(__NR_read, fd, (long)buf, (long)len); }
static inline long sys_write(long fd, const void* buf, unsigned long len) {
	return sys_call3(__NR_write, fd, (long)buf, (long)len);
}
static inline long sys_close(long fd) { return sys_call1(__NR_close, fd); }
static inline long sys_fstat(long fd, struct stat* st) { return sys_call3(__NR_fstat, fd, (long)st, 0); }
static inline long sys_lseek(long fd, long off, long whence) { return sys_call3(__NR_lseek, fd, off, whence); }
static inline long sys_openat(long dirfd, const char* path, long flags, long mode) {
	return sys_call6(__NR_openat, dirfd, (long)path, flags, mode, 0, 0);
}
static inline long sys_mmap(void* addr, size_t len, long prot, long flags, long fd, long off) {
	return sys_call6(__NR_mmap, (long)addr, (long)len, prot, flags, fd, off);
}
static inline long sys_munmap(void* addr, size_t len) { return sys_call3(__NR_munmap, (long)addr, (long)len, 0); }

__attribute__((noreturn)) void _exit(int code) {
	(void)sys_call1(__NR_exit, code);
	__builtin_unreachable();
}

// --- libc-like syscall wrappers used by the existing code ---

ssize_t read(int fd, void* buf, size_t count) {
	long r = sys_read(fd, buf, (unsigned long)count);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (ssize_t)r;
}

ssize_t write(int fd, const void* buf, size_t count) {
	long r = sys_write(fd, buf, (unsigned long)count);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (ssize_t)r;
}

ssize_t writev(int fd, const struct iovec* iov, int iovcnt) {
	long r = sys_call3(__NR_writev, fd, (long)iov, iovcnt);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (ssize_t)r;
}

int pipe(int fds[2]) {
	long r = sys_call1(__NR_pipe, (long)fds);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return 0;
}

pid_t fork(void) {
	long r = sys_call1(__NR_fork, 0);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (pid_t)r;
}

pid_t waitpid(pid_t pid, int* status, int options) {
	long r = sys_call6(__NR_wait4, pid, (long)status, options, 0, 0, 0);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (pid_t)r;
}

int close(int fd) {
	long r = sys_close(fd);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return 0;
}

int fstat(int fd, struct stat* st) {
	long r = sys_fstat(fd, st);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return 0;
}

off_t lseek(int fd, off_t offset, int whence) {
	long r = sys_lseek(fd, (long)offset, whence);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return (off_t)-1;
	}
	return (off_t)r;
}

int open(const char* pathname, int flags, ...) {
	mode_t mode = 0;
	if (flags & O_CREAT) {
		// manual varargs: mode is the next stack slot in the SysV ABI
		// Use compiler built-in va_list is okay (header-only), but keep it simple.
		__builtin_va_list ap;
		__builtin_va_start(ap, flags);
		mode = (mode_t)__builtin_va_arg(ap, int);
		__builtin_va_end(ap);
	}
	long r = sys_openat(-100 /*AT_FDCWD*/, pathname, flags, mode);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return (int)r;
}

void* mmap(void* addr, size_t length, int prot, int flags, int fd, off_t offset) {
	long r = sys_mmap(addr, length, prot, flags, fd, (long)offset);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return MAP_FAILED;
	}
	return (void*)r;
}

int munmap(void* addr, size_t length) {
	long r = sys_munmap(addr, length);
	if (r < 0) {
		*__errno_location() = (int)-r;
		return -1;
	}
	return 0;
}

int clock_gettime(clockid_t clock, struct timespec* ts) {
	long r = sys_call3(__NR_clock_gettime, clock, (long)ts, 0);
	if (r < 0) {
		errno = (int)-r;
		return -1;
	}
	return 0;
}

static size_t align16(size_t n) { return (n + 15u) & ~(size_t)15u; }

void* malloc(size_t size) {
	if (size == 0) size = 1;
	if (size > SIZE_MAX - sizeof(size_t) - 15u) {
		errno = ENOMEM;
		return NULL;
	}
	size_t total = align16(size + sizeof(size_t));
	void* p = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED) return NULL;
	*(size_t*)p = total;
	return (uint8_t*)p + sizeof(size_t);
}

void free(void* ptr) {
	if (!ptr) return;
	uint8_t* base = (uint8_t*)ptr - sizeof(size_t);
	size_t total = *(size_t*)base;
	(void)munmap(base, total);
}

void* calloc(size_t nmemb, size_t size) {
	size_t total;
	if (__builtin_mul_overflow(nmemb, size, &total)) {
		*__errno_location() = ENOMEM;
		return NULL;
	}
	void* p = malloc(total);
	if (!p) return NULL;
	memset(p, 0, total);
	return p;
}

void* realloc(void* ptr, size_t size) {
	if (!ptr) return malloc(size);
	if (size == 0) {
		free(ptr);
		return NULL;
	}

	uint8_t* base = (uint8_t*)ptr - sizeof(size_t);
	size_t old_total = *(size_t*)base;
	size_t old_payload = (old_total > sizeof(size_t)) ? (old_total - sizeof(size_t)) : 0;

	void* out = malloc(size);
	if (!out) return NULL;

	size_t n = (old_payload < size) ? old_payload : size;
	memcpy(out, ptr, n);
	free(ptr);
	return out;
}
