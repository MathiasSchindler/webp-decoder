#pragma once

#include "enc_rgb_to_yuv.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { ENC_VP8_SEGMENT_COUNT = 4 };

typedef struct {
	unsigned activity, mean, gradient, direction, high, residual, chroma;
} EncPhotoFeatures;

EncPhotoFeatures enc_photo_features(const EncYuv420Image* yuv, uint32_t x, uint32_t y);

uint16_t enc_vp8_luma_activity(const EncYuv420Image* yuv, uint32_t x, uint32_t y);

typedef struct {
	uint8_t* ids;
	size_t count;
	int8_t dq[ENC_VP8_SEGMENT_COUNT];
	uint8_t prob[3];
} EncVp8Segmentation;

// The caller frees ids. An empty map means no useful split or quantizer delta.
int enc_vp8_segmentation_from_luma(const EncYuv420Image* yuv, int qindex, EncVp8Segmentation* out);
int enc_vp8_segmentation_from_detail(const EncYuv420Image* yuv, int qindex, int strength, EncVp8Segmentation* out);
int enc_vp8_segmentation_dark_edges(const EncYuv420Image* yuv, int qindex, int strength, EncVp8Segmentation* out);
int enc_vp8_segmentation_classes(const EncYuv420Image* yuv, int qindex, int strength, int classes, int smooth,
                                 EncVp8Segmentation* out);

static inline int enc_vp8_segmentation_valid(const EncVp8Segmentation* seg, size_t count) {
	if (!seg) return 1;
	if (!seg->ids || seg->count != count || !seg->prob[0] || !seg->prob[1] || !seg->prob[2]) return 0;
	for (int i = 0; i < ENC_VP8_SEGMENT_COUNT; i++) {
		if (seg->dq[i] < -127) return 0;
	}
	for (size_t i = 0; i < count; i++) {
		if (seg->ids[i] >= ENC_VP8_SEGMENT_COUNT) return 0;
	}
	return 1;
}

#ifdef __cplusplus
}
#endif
