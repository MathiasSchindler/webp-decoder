#include "win32.h"
#include "../../common/os.h"

#include <errno.h>
#include <stdlib.h>

int* webp_errno(void) {
	static int error;
	return &error;
}

static int file_error(uint32_t error) {
	switch (error) {
		case 2: case 3: return ENOENT;
		case 5: case 32: return EACCES;
		case 6: return EBADF;
		case 8: case 14: return ENOMEM;
		case 87: case 123: return EINVAL;
		case 109: case 232: return EPIPE;
		case 39: case 112: return ENOSPC;
		default: return EIO;
	}
}

static WinHandle open_file(const char* path, uint32_t access, uint32_t share, uint32_t creation) {
	const int len = MultiByteToWideChar(WIN_UTF8, WIN_MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
	if (len == 0) {
		errno = file_error(GetLastError());
		return WIN_INVALID_HANDLE;
	}
	WinChar* wide = malloc((size_t)len * sizeof(*wide));
	if (!wide) return WIN_INVALID_HANDLE;
	WinHandle file = WIN_INVALID_HANDLE;
	if (MultiByteToWideChar(WIN_UTF8, WIN_MB_ERR_INVALID_CHARS, path, -1, wide, len) != 0) {
		file = CreateFileW(wide, access, share, NULL, creation, WIN_FILE_ATTRIBUTE_NORMAL, NULL);
	}
	if (file == WIN_INVALID_HANDLE) errno = file_error(GetLastError());
	free(wide);
	return file;
}

static WinHandle native_handle(OsFile file) {
	if (file == OS_STDOUT) return GetStdHandle(WIN_STD_OUTPUT_HANDLE);
	if (file == OS_STDERR) return GetStdHandle(WIN_STD_ERROR_HANDLE);
	return (WinHandle)file;
}

OsFile os_open_output(const char* path) {
	return (OsFile)open_file(path, WIN_GENERIC_WRITE, 0, WIN_CREATE_ALWAYS);
}

int os_close(OsFile file) {
	if (CloseHandle(native_handle(file))) return 0;
	errno = file_error(GetLastError());
	return -1;
}

int os_map_file_readonly(const char* path, ByteSpan* out_span) {
	if (!out_span) {
		errno = EINVAL;
		return -1;
	}
	*out_span = (ByteSpan){0};
	WinHandle file = open_file(path, WIN_GENERIC_READ, WIN_FILE_SHARE_READ, WIN_OPEN_EXISTING);
	if (file == WIN_INVALID_HANDLE) return -1;

	int64_t length;
	if (!GetFileSizeEx(file, &length)) {
		errno = file_error(GetLastError());
		(void)CloseHandle(file);
		return -1;
	}
	if (length <= 0) {
		(void)CloseHandle(file);
		errno = EINVAL;
		return -1;
	}
	WinHandle mapping = CreateFileMappingW(file, NULL, WIN_PAGE_READONLY, 0, 0, NULL);
	if (!mapping) errno = file_error(GetLastError());
	(void)CloseHandle(file);
	if (!mapping) return -1;
	const void* view = MapViewOfFile(mapping, WIN_FILE_MAP_READ, 0, 0, (size_t)length);
	if (!view) errno = file_error(GetLastError());
	(void)CloseHandle(mapping);
	if (!view) return -1;
	*out_span = (ByteSpan){view, (size_t)length};
	return 0;
}

void os_unmap_file(ByteSpan span) {
	if (span.data) (void)UnmapViewOfFile(span.data);
}

int os_write_all(OsFile file, const void* buf, size_t len) {
	const uint8_t* src = buf;
	WinHandle handle = native_handle(file);
	if (!handle || handle == WIN_INVALID_HANDLE) {
		errno = EBADF;
		return -1;
	}
	while (len) {
		const uint32_t chunk = len > (1u << 20) ? (1u << 20) : (uint32_t)len;
		uint32_t n;
		if (!WriteFile(handle, src, chunk, &n, NULL)) {
			errno = file_error(GetLastError());
			return -1;
		}
		if (n == 0) {
			errno = EIO;
			return -1;
		}
		src += n;
		len -= n;
	}
	return 0;
}

int os_write_rows(OsFile file, const uint8_t* plane, size_t width, size_t height, size_t stride) {
	if (stride == width) return os_write_all(file, plane, width * height);
	for (size_t y = 0; y < height; y++) {
		if (os_write_all(file, plane + y * stride, width) != 0) return -1;
	}
	return 0;
}

uint64_t os_monotonic_raw_ns(void) {
	static uint64_t frequency;
	int64_t counter;
	if (frequency == 0) {
		int64_t hz;
		if (!QueryPerformanceFrequency(&hz) || hz <= 0 || (uint64_t)hz > UINT64_MAX / 1000000000u) return 0;
		frequency = (uint64_t)hz;
	}
	if (!QueryPerformanceCounter(&counter) || counter < 0) return 0;
	const uint64_t ticks = (uint64_t)counter;
	return (ticks / frequency) * 1000000000u + ((ticks % frequency) * 1000000000u) / frequency;
}

void* malloc(size_t size) {
	void* ptr = HeapAlloc(GetProcessHeap(), 0, size ? size : 1);
	if (!ptr) errno = ENOMEM;
	return ptr;
}

void* calloc(size_t count, size_t size) {
	if (count && size > SIZE_MAX / count) {
		errno = ENOMEM;
		return NULL;
	}
	const size_t bytes = count * size;
	void* ptr = HeapAlloc(GetProcessHeap(), WIN_HEAP_ZERO_MEMORY, bytes ? bytes : 1);
	if (!ptr) errno = ENOMEM;
	return ptr;
}

void* realloc(void* ptr, size_t size) {
	if (!ptr) return malloc(size);
	if (!size) {
		free(ptr);
		return NULL;
	}
	void* grown = HeapReAlloc(GetProcessHeap(), 0, ptr, size);
	if (!grown) errno = ENOMEM;
	return grown;
}

void free(void* ptr) {
	if (ptr) (void)HeapFree(GetProcessHeap(), 0, ptr);
}
