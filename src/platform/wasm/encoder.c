#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../../common/os.h"
#include "../../encoder/enc_png.h"
#include "../parallel.h"

extern unsigned char __heap_base;
extern int encoder_main(int argc, char** argv);
__attribute__((import_module("env"), import_name("write_chunk")))
extern void write_chunk(int error, const void* data, size_t length);

static EncPngImage input;
static size_t cursor;
static int error_number;

int* webp_errno(void) { return &error_number; }

// One fresh instance per encode. All allocations live until the worker exits.
void* malloc(size_t size) {
	if (!cursor) cursor = (size_t)&__heap_base;
	if (size > SIZE_MAX - cursor - 31) goto failed;
	const size_t start = cursor + 16;
	const size_t end = (start + size + 15) & ~(size_t)15;
	const size_t pages = end / 65536 + (end % 65536 != 0);
	const size_t current = __builtin_wasm_memory_size(0);
	if (pages > current && __builtin_wasm_memory_grow(0, pages - current) == SIZE_MAX) goto failed;
	cursor = end;
	((size_t*)start)[-1] = size;
	return (void*)start;
failed:
	errno = ENOMEM;
	return NULL;
}

void free(void* ptr) { (void)ptr; }

void* calloc(size_t count, size_t size) {
	if (size && count > SIZE_MAX / size) {
		errno = ENOMEM;
		return NULL;
	}
	return malloc(count * size); // Fresh Wasm pages are zero-initialized.
}

void* realloc(void* ptr, size_t size) {
	if (!ptr) return malloc(size);
	size_t old = ((size_t*)ptr)[-1];
	if (old >= size) return ptr;
	void* next = malloc(size);
	if (next) memcpy(next, ptr, old);
	return next;
}

uint8_t* prepare(unsigned width, unsigned height) {
	if (input.data || !width || !height || width > 16383 || height > 16383 ||
	    width * height > 12000000) return NULL;
	input = (EncPngImage){width, height, 4, malloc(width * height * 4)};
	return input.data;
}

// The browser has already decoded the source into opaque RGBA pixels.
int enc_png_read_file_profiled(const char* path, EncPngImage* img, EncProfile* profile) {
	(void)path;
	(void)profile;
	*img = input;
	return 0;
}

void enc_png_free(EncPngImage* img) { free(img->data); }

OsFile os_open_output(const char* path) { (void)path; return OS_STDOUT; }
int os_close(OsFile file) { (void)file; return 0; }
int os_write_all(OsFile file, const void* buf, size_t len) {
	write_chunk(file == OS_STDERR, buf, len);
	return 0;
}

uint64_t os_monotonic_raw_ns(void) { return 0; } // Profiling is disabled.

int os_parallel_run(unsigned count, OsParallelJob job, void* context) {
	for (unsigned i = 0; i < count; i++) if (job(i, context)) return -1;
	return 0;
}

int encode(unsigned quality, unsigned preset, unsigned filter) {
	if (!input.data || quality > 100 || preset > 2 || filter > 2) return -1;
	char q[] = {'0' + quality / 100, '0' + quality / 10 % 10, '0' + quality % 10, 0};
	char* args[9] = {"encoder", "--q", q};
	int n = 3;
	if (preset == 1) {
		args[n++] = "--photo-trial";
		args[n++] = "perceptual";
	} else if (preset == 2) {
		args[n++] = "--mode";
		args[n++] = "bpred";
	}
	if (filter) args[n++] = filter == 1 ? "--loopfilter" : "--no-loopfilter";
	args[n++] = "image";
	args[n++] = "output.webp";
	int result = encoder_main(n, args);
	return result && errno == ENOMEM ? -2 : result;
}
