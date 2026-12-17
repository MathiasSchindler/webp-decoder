#include "enc_rgb_to_yuv.h"
#include "../vp8/vp8_yuv_rgb.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static uint64_t reconstruct(const EncYuv420Image* im, const uint8_t* input, unsigned channels, uint8_t* rgb) {
	const size_t stride = (size_t)im->width * 3;
	for (unsigned y = 0; y < im->height;) {
		const int pair = y && y + 1 < im->height;
		const size_t a = (size_t)(y / 2) * im->uv_stride;
		const size_t b = pair ? a + im->uv_stride : a;
		const uint8_t* src = im->y + (size_t)y * im->y_stride;
		uint8_t* dst = rgb + y * stride;
		vp8_upsample_rgb_line_pair(src, pair ? src + im->y_stride : NULL, im->u + a, im->v + a,
		                           im->u + b, im->v + b, dst, pair ? dst + stride : NULL, im->width);
		y += pair ? 2 : 1;
	}
	uint64_t error = 0;
	for (size_t i = 0; i < (size_t)im->width * im->height; i++) {
		for (unsigned c = 0; c < 3; c++) {
			const int d = input[channels * i + c] - rgb[3 * i + c];
			error += d * d;
		}
	}
	return error;
}

static uint8_t adjust(int value, int error, int n, int min_delta) {
	int delta = error / (256 * n);
	if (delta > -min_delta && delta < min_delta) return (uint8_t)value;
	value += delta < -6 ? -6 : delta > 6 ? 6 : delta;
	return (uint8_t)(value < 16 ? 16 : value > 240 ? 240 : value);
}

int enc_refine_chroma(EncYuv420Image* im, const uint8_t* input, unsigned channels, unsigned iterations, int min_delta) {
	if (!im || !input || !im->width || !im->height || im->width > 16383 || im->height > 16383 ||
	    min_delta < 0 || (channels != 3 && channels != 4) || im->uv_stride != (im->width + 1) / 2) {
		errno = EINVAL;
		return -1;
	}
	const size_t size = (size_t)im->uv_stride * ((im->height + 1) / 2);
	uint8_t* scratch = malloc(2 * size + (size_t)im->width * im->height * 3);
	if (!scratch) {
		errno = ENOMEM;
		return -1;
	}
	EncYuv420Image trial = *im;
	trial.u = scratch;
	trial.v = scratch + size;
	uint8_t* rgb = scratch + 2 * size;
	uint64_t best = reconstruct(im, input, channels, rgb);
	for (unsigned pass = 0; pass < iterations; pass++) {
		for (unsigned y = 0; y < im->height; y += 2) {
			for (unsigned x = 0; x < im->width; x += 2) {
				int r = 0, g = 0, b = 0, n = 0;
				for (unsigned j = y; j < y + 2 && j < im->height; j++) {
					for (unsigned i = x; i < x + 2 && i < im->width; i++) {
						const size_t p = (size_t)j * im->width + i;
						r += input[p * channels] - rgb[p * 3];
						g += input[p * channels + 1] - rgb[p * 3 + 1];
						b += input[p * channels + 2] - rgb[p * 3 + 2];
						n++;
					}
				}
				const size_t k = (size_t)(y / 2) * im->uv_stride + x / 2;
				trial.u[k] = adjust(im->u[k], -38 * r - 74 * g + 112 * b, n, min_delta);
				trial.v[k] = adjust(im->v[k], 112 * r - 94 * g - 18 * b, n, min_delta);
			}
		}
		const uint64_t error = reconstruct(&trial, input, channels, rgb);
		if (error >= best) break;
		best = error;
		memcpy(im->u, trial.u, size);
		memcpy(im->v, trial.v, size);
	}
	free(scratch);
	return 0;
}
