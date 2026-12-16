#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
	const uint8_t* data;
	size_t size;
} ByteSpan;

typedef intptr_t OsFile;
#define OS_STDOUT ((OsFile)INTPTR_MIN)
#define OS_STDERR ((OsFile)(INTPTR_MIN + 1))
#define OS_INVALID_FILE ((OsFile)-1)

// Maps a file read-only. Returns 0 on success.
int os_map_file_readonly(const char* path, ByteSpan* out_span);
void os_unmap_file(ByteSpan span);

OsFile os_open_output(const char* path);
int os_close(OsFile file);
int os_write_all(OsFile file, const void* buf, size_t len);
int os_write_rows(OsFile file, const uint8_t* plane, size_t width, size_t height, size_t stride);

// Monotonic nanosecond timestamp for opt-in profiling.
uint64_t os_monotonic_raw_ns(void);
