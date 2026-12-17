#pragma once

#include <stdint.h>
#include <stddef.h>

#include "enc_rgb_to_yuv.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint8_t use_simple;   // 0/1
	uint8_t level;        // 0..63
	uint8_t sharpness;    // 0..7
	uint8_t use_lf_delta; // 0/1 (not used yet)
} EncVp8LoopFilterParams;

enum {
	ENC_FILTER_GRADIENT = 1,
	ENC_FILTER_STABLE = 2,
	ENC_FILTER_DETAIL_TIE = 4,
	ENC_FILTER_CONFIDENT = 8,
	ENC_FILTER_SILHOUETTE = 16,
};

// Deterministic loopfilter parameter selection.
// This is intentionally a simple heuristic for now, but mirrors the general
// VP8 intent: stronger filtering at lower quality (higher qindex).
void enc_vp8_loopfilter_from_qindex(uint8_t qindex, EncVp8LoopFilterParams* out);
// Normal VP8 subblock edges on a packed, 4-pixel-aligned scratch tile.
void enc_vp8_filter_internal(uint8_t* pixels, int width, int height, int level);

// Choose a normal filter level by scoring the original and reconstructed
// samples along a bounded set of VP8 block edges.
void enc_vp8_loopfilter_auto(uint8_t qindex, const EncYuv420Image* source, const EncYuv420Image* recon,
                            const uint8_t* y_modes, const int16_t* coeffs, size_t coeffs_per_mb,
                            unsigned policy, EncVp8LoopFilterParams* out);

#ifdef __cplusplus
}
#endif
