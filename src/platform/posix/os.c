#define _GNU_SOURCE

#include "../../common/os.h"

#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>

static int native_fd(OsFile file) {
	if (file == OS_STDOUT) return STDOUT_FILENO;
	if (file == OS_STDERR) return STDERR_FILENO;
	return (int)file;
}

OsFile os_open_output(const char* path) {
	return open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
}

int os_close(OsFile file) {
	return close(native_fd(file));
}

int os_map_file_readonly(const char* path, ByteSpan* out_span) {
	if (!out_span) return -1;
	out_span->data = NULL;
	out_span->size = 0;

	int fd = open(path, O_RDONLY);
	if (fd < 0) return -1;

	struct stat st;
	if (fstat(fd, &st) != 0) {
		close(fd);
		return -1;
	}
	if (st.st_size <= 0) {
		close(fd);
		errno = EINVAL;
		return -1;
	}

	size_t size = (size_t)st.st_size;
	void* p = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	int saved_errno = errno;
	close(fd);
	errno = saved_errno;
	if (p == MAP_FAILED) return -1;

	out_span->data = (const uint8_t*)p;
	out_span->size = size;
	return 0;
}

void os_unmap_file(ByteSpan span) {
	if (!span.data || span.size == 0) return;
	munmap((void*)span.data, span.size);
}

int os_write_all(OsFile file, const void* buf, size_t len) {
	const int fd = native_fd(file);
	const uint8_t* p = (const uint8_t*)buf;
	size_t off = 0;
	while (off < len) {
		ssize_t n = write(fd, p + off, len - off);
		if (n < 0) {
			if (errno == EINTR) continue;
			return -1;
		}
		if (n == 0) {
			errno = EIO;
			return -1;
		}
		off += (size_t)n;
	}
	return 0;
}

int os_write_rows(OsFile file, const uint8_t* plane, size_t width, size_t height, size_t stride) {
	if (stride == width) return os_write_all(file, plane, width * height);

	const int fd = native_fd(file);
	struct iovec rows[128];
	const size_t max_rows = sizeof(rows) / sizeof(rows[0]);
	for (size_t y = 0; y < height;) {
		const size_t n = height - y < max_rows ? height - y : max_rows;
		for (size_t i = 0; i < n; i++) {
			rows[i].iov_base = (void*)(plane + (y + i) * stride);
			rows[i].iov_len = width;
		}
		for (size_t i = 0; i < n;) {
			ssize_t written = writev(fd, rows + i, (int)(n - i));
			if (written < 0) {
				if (errno == EINTR) continue;
				return -1;
			}
			if (written == 0) {
				errno = EIO;
				return -1;
			}
			size_t bytes = (size_t)written;
			while (i < n && bytes >= rows[i].iov_len) bytes -= rows[i++].iov_len;
			if (bytes != 0) {
				rows[i].iov_base = (uint8_t*)rows[i].iov_base + bytes;
				rows[i].iov_len -= bytes;
			}
		}
		y += n;
	}
	return 0;
}

uint64_t os_monotonic_raw_ns(void) {
	struct timespec ts;
#ifdef CLOCK_MONOTONIC_RAW
	const clockid_t clock_id = CLOCK_MONOTONIC_RAW;
#else
	const clockid_t clock_id = CLOCK_MONOTONIC;
#endif
	if (clock_gettime(clock_id, &ts) != 0) return 0;
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
