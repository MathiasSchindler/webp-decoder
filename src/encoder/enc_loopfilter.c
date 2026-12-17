#include "enc_loopfilter.h"
#include "../vp8/vp8_lf_edges.h"

#include <errno.h>
#include <string.h>

static uint8_t clamp_u8(int v, int lo, int hi) {
	if (v < lo) return (uint8_t)lo;
	if (v > hi) return (uint8_t)hi;
	return (uint8_t)v;
}

void enc_vp8_loopfilter_from_qindex(uint8_t qindex, EncVp8LoopFilterParams* out) {
	if (!out) {
		errno = EINVAL;
		return;
	}

	// qindex is 0..127. Map it deterministically to VP8 loopfilter params.
	//
	// Keep this mapping aligned with libwebp defaults for apples-to-apples
	// comparisons. Empirically, cwebp uses sharpness=0 and a relatively low
	// filter level for most qindex values.
	//
	// We approximate cwebp's behavior with a small piecewise-linear curve anchored
	// on observed points (qindex -> level):
	//   0->0, 9->3, 26->8, 38->11, 75->29, 127->63
	int level;
	const int sharpness = 0;
	if (qindex <= 26) {
		level = ((int)qindex * 8 + 13) / 26; // round(qindex * 8/26)
	} else if (qindex <= 38) {
		level = 8 + (((int)qindex - 26) * 3 + 6) / 12; // round((q-26) * 3/12)
	} else if (qindex <= 75) {
		level = 11 + (((int)qindex - 38) * 18 + 18) / 37; // round((q-38) * 18/37)
	} else {
		level = 29 + (((int)qindex - 75) * 34 + 26) / 52; // round((q-75) * 34/52)
	}

	// Experiment 1: slightly stronger filtering in the typical photo range.
	// This can improve SSIM at equal size by reducing blockiness/ringing.
	// Kept deterministic and monotone.
	if (qindex >= 32) level += 1;
	if (qindex >= 64) level += 1;
	if (qindex >= 96) level += 1;

	*out = (EncVp8LoopFilterParams){
		.use_simple = 0,
		.level = clamp_u8(level, 0, 63),
		.sharpness = clamp_u8(sharpness, 0, 7),
		.use_lf_delta = 0,
	};
}

typedef struct {
	int level;
	uint64_t error;
	uint64_t lost_detail;
} FilterTrial;

enum { FILTER_TRIAL_COUNT = 5, FILTER_SAMPLE_LIMIT = 256 };

static int hev_threshold(int level) {
	return (level >= 15) + (level >= 40);
}

void enc_vp8_filter_internal(uint8_t* pixels, int width, int height, int level) {
	if (!level) return;
	for (int direction = 0; direction < 2; direction++) {
		const int step = direction ? width : 1;
		for (int edge = 4; edge < (direction ? height : width); edge += 4) {
			for (int i = 0; i < (direction ? width : height); i++) {
				uint8_t* q = pixels + edge * step + i * (direction ? 1 : width);
				if (vp8_lf_normal_threshold(q, step, level, level))
					vp8_lf_filter_common(q, step, vp8_lf_high_edge_variance(q, step, hev_threshold(level)));
			}
		}
	}
}

static void score_edge(const uint8_t* source, int source_step, const uint8_t* recon, int recon_step,
                       int mb_edge, unsigned policy, FilterTrial trials[FILTER_TRIAL_COUNT]) {
	uint8_t original[8], before[8];
	for (int k = -4; k < 4; k++) {
		original[4 + k] = source[k * source_step];
		before[4 + k] = recon[k * recon_step];
	}
	// Level only selects bypass, normal filtering or high-edge-variance filtering.
	// For this edge all trials selecting the same taps produce identical pixels.
	uint32_t error[3], detail[3];
	unsigned scored = 0;
	for (int i = 0; i < FILTER_TRIAL_COUNT; i++) {
		const int level = trials[i].level;
		const int edge_limit = mb_edge ? level + 2 : level;
		int taps = 0;
		if (level && vp8_lf_normal_threshold(before + 4, 1, edge_limit, level))
			taps = 1 + vp8_lf_high_edge_variance(before + 4, 1, hev_threshold(level));
		if (scored & (1u << taps)) {
			trials[i].error += error[taps];
			trials[i].lost_detail += detail[taps];
			continue;
		}
		uint8_t sample[8];
		memcpy(sample, before, sizeof(sample));
		uint8_t* q = sample + 4;
		if (taps) {
			const int hev = taps == 2;
			if (mb_edge && !hev) vp8_lf_filter_mb_edge(q, 1);
			else vp8_lf_filter_common(q, 1, hev);
		}
		uint32_t sse = 0, lost = 0;
		for (int k = 1; k < 7; k++) {
			const int diff = (int)sample[k] - (int)original[k];
			sse += (uint32_t)(diff * diff);
		}
		if (policy & (ENC_FILTER_GRADIENT | ENC_FILTER_DETAIL_TIE)) {
			// Penalize lost detail, not the removal of an artificial block step.
			for (int k = 1; k < 8; k++) {
				const int src = original[k] - original[k - 1];
				const int dst = sample[k] - sample[k - 1];
				const int loss = (src < 0 ? -src : src) - (dst < 0 ? -dst : dst);
				if (loss > 0) lost += (uint32_t)(loss * loss);
			}
		}
		scored |= 1u << taps;
		error[taps] = sse;
		detail[taps] = lost;
		trials[i].error += sse;
		trials[i].lost_detail += lost;
	}
}

static void score_mb_plane(const uint8_t* source, const uint8_t* recon, uint32_t source_stride,
                           uint32_t recon_stride, uint32_t width, uint32_t height,
                           uint32_t mb_x, uint32_t mb_y, uint32_t block, int subblocks,
                           unsigned policy, FilterTrial trials[FILTER_TRIAL_COUNT]) {
	const uint32_t x = mb_x * block, y = mb_y * block;
	for (uint32_t edge = 0; edge < block && (edge == 0 || subblocks); edge += 4) {
		const uint32_t ex = x + edge, ey = y + edge;
		for (uint32_t offset = 1; offset < block; offset += 4) {
			if (ex >= 4u && ex + 3u < width && y + offset < height) {
				score_edge(source + (size_t)(y + offset) * source_stride + ex, 1,
				           recon + (size_t)(y + offset) * recon_stride + ex, 1,
				           edge == 0, policy, trials);
			}
			if (ey >= 4u && ey + 3u < height && x + offset < width) {
				score_edge(source + (size_t)ey * source_stride + x + offset, (int)source_stride,
				           recon + (size_t)ey * recon_stride + x + offset, (int)recon_stride,
				           edge == 0, policy, trials);
			}
		}
	}
}

void enc_vp8_loopfilter_auto(uint8_t qindex, const EncYuv420Image* source, const EncYuv420Image* recon,
                            const uint8_t* y_modes, const int16_t* coeffs, size_t coeffs_per_mb,
                            unsigned policy, EncVp8LoopFilterParams* out) {
	enc_vp8_loopfilter_from_qindex(qindex, out);
	const int base = out->level;
	if (base == 0) return;
	FilterTrial trials[FILTER_TRIAL_COUNT] = {
		{.level = base}, {.level = 0}, {.level = (2 * base + 1) / 3},
		{.level = clamp_u8(base + (base + 1) / 2, 0, 63)}, {.level = clamp_u8(2 * base, 0, 63)},
	};
	FilterTrial odd[FILTER_TRIAL_COUNT];
	for (int i = 0; i < FILTER_TRIAL_COUNT; i++) odd[i] = trials[i];
	const uint32_t width = source->width, height = source->height;
	const uint32_t cols = (width + 15u) / 16u;
	const uint32_t total = cols * ((height + 15u) / 16u);
	const uint32_t samples = total < FILTER_SAMPLE_LIMIT ? total : FILTER_SAMPLE_LIMIT;
	const uint32_t uv_w = (width + 1u) / 2u, uv_h = (height + 1u) / 2u;
	for (uint32_t i = 0; i < samples; i++) {
		const uint32_t lo = i * total / samples;
		const uint32_t hi = (i + 1u) * total / samples;
		const uint32_t mb = lo + (i * 37u) % (hi - lo);
		int subblocks = y_modes[mb] == 4;
		for (size_t k = 0; !subblocks && k < coeffs_per_mb; k++) {
			subblocks = coeffs[(size_t)mb * coeffs_per_mb + k] != 0;
		}
		const uint32_t x = mb % cols, y = mb / cols;
		FilterTrial* group = (policy & ENC_FILTER_CONFIDENT) && (i & 1) ? odd : trials;
		score_mb_plane(source->y, recon->y, source->y_stride, recon->y_stride,
		               width, height, x, y, 16, subblocks, policy, group);
		score_mb_plane(source->u, recon->u, source->uv_stride, recon->uv_stride,
		               uv_w, uv_h, x, y, 8, subblocks, policy, group);
		score_mb_plane(source->v, recon->v, source->uv_stride, recon->uv_stride,
		               uv_w, uv_h, x, y, 8, subblocks, policy, group);
	}
	if (policy & ENC_FILTER_CONFIDENT) {
		for (int i = 0; i < FILTER_TRIAL_COUNT; i++) {
			trials[i].error += odd[i].error;
			trials[i].lost_detail += odd[i].lost_detail;
		}
	}
	if (policy & ENC_FILTER_GRADIENT) {
		for (int i = 0; i < FILTER_TRIAL_COUNT; i++) trials[i].error += trials[i].lost_detail;
	}
	int best = 0;
	for (int i = 1; i < FILTER_TRIAL_COUNT; i++) {
		if (trials[i].error < trials[best].error) best = i;
	}
	// Isolated edges only approximate the full filtering pass.
	int selected = trials[best].error * 1000u < trials[0].error * 997u ? best : 0;
	if (policy & ENC_FILTER_STABLE) {
		// Compare every candidate to the same minimum; never disable on a near tie.
		for (int i = 0; i < FILTER_TRIAL_COUNT; i++) {
			// Both interleaved samples must independently prefer the gentler level.
			if (policy & ENC_FILTER_CONFIDENT) {
				if (hev_threshold(trials[i].level) != hev_threshold(trials[selected].level)) continue;
				const uint64_t a = odd[i].error + odd[i].lost_detail;
				const uint64_t b = odd[selected].error + odd[selected].lost_detail;
				if (a >= b || trials[i].error + trials[i].lost_detail - a >=
				              trials[selected].error + trials[selected].lost_detail - b) continue;
			}
			if (trials[i].level > 0 && trials[i].level < trials[selected].level &&
			    (!(policy & ENC_FILTER_DETAIL_TIE) ||
			     trials[i].error + trials[i].lost_detail < trials[selected].error + trials[selected].lost_detail) &&
			    trials[i].error * 997u <= trials[best].error * 1000u)
				selected = i;
		}
	}
	// Keep a level boost from widening the filter across a dark silhouette.
	if ((policy & ENC_FILTER_SILHOUETTE) && hev_threshold(base) < 2 && hev_threshold(trials[selected].level) == 2)
		selected = 0;
	out->level = (uint8_t)trials[selected].level;
}
