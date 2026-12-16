#pragma once

#include <stddef.h>
#include <stdint.h>

#include "enc_profile.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EncPngImage {
	uint32_t width;
	uint32_t height;
	uint8_t channels; /* 3 = RGB, 4 = RGBA */
	uint8_t* data;    /* tightly packed, row-major */
} EncPngImage;

/*
Reads a PNG file into memory.

Supported subset:
- 8- or 16-bit samples (16-bit samples are reduced to their high byte)
- grayscale, grayscale-alpha, RGB, or RGBA (grayscale is expanded to RGB)
- non-interlaced
- standard DEFLATE/zlib-compressed IDAT

Returns 0 on success, -1 on failure.
*/
int enc_png_read_file(const char* path, EncPngImage* out_img);
int enc_png_read_file_profiled(const char* path, EncPngImage* out_img, EncProfile* profile);

void enc_png_free(EncPngImage* img);

#ifdef __cplusplus
}
#endif
