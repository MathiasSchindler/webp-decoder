#include "enc_recon.h"

#include "enc_transform.h"
#include "enc_quant.h"
#include "enc_vp8_tokens.h"
#include "../vp8/vp8_pred.h"
#include "../vp8/vp8_partitions.h"
#include "../vp8/vp8_transform.h"
#include "../vp8/vp8_yuv_rgb.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#if defined(__ARM_NEON) && !defined(ENC_SCALAR_SSE)
#include <arm_neon.h>
#endif

static inline uint8_t clamp255_i32(int32_t v) {
	if (v < 0) return 0;
	if (v > 255) return 255;
	return (uint8_t)v;
}
static int rdo_scale_step_pct(int step, uint32_t pct) {
	if (pct == 0) pct = 100;
	uint64_t v = (uint64_t)(uint32_t)step * (uint64_t)pct;
	v = (v + 50u) / 100u;
	if (v < 1u) v = 1u;
	if (v > 2047u) v = 2047u;
	return (int)v;
}

static uint8_t dc_value(const uint8_t* left, const uint8_t* top, int size, int round, int shift);
static uint8_t load_clamped(const uint8_t* plane, uint32_t stride, uint32_t w, uint32_t h, uint32_t x, uint32_t y);

typedef enum {
	VP8_I16_DC_PRED = 0,
	VP8_I16_V_PRED = 1,
	VP8_I16_H_PRED = 2,
	VP8_I16_TM_PRED = 3,
} Vp8I16Mode;

typedef enum {
	B_DC_PRED = 0,
	B_TM_PRED = 1,
	B_VE_PRED = 2,
	B_HE_PRED = 3,
	B_LD_PRED = 4,
	B_RD_PRED = 5,
	B_VR_PRED = 6,
	B_VL_PRED = 7,
	B_HD_PRED = 8,
	B_HU_PRED = 9,
} Vp8BMode;

static inline int16_t rdo_quant_one(int16_t c, int step) {
	// Match enc_vp8_quantize4x4_inplace() rounding.
	if (step <= 0) return 0;
	int v = (int)c;
	int sign = 1;
	if (v < 0) {
		sign = -1;
		v = -v;
	}
	const int q = (v + (step >> 1)) / step;
	const int r = sign * q;
	if (r < -32768) return (int16_t)-32768;
	if (r > 32767) return (int16_t)32767;
	return (int16_t)r;
}

static inline int16_t rdo_quant_one_ac_deadzone_pct(int16_t c, int step, uint32_t deadzone_pct) {
	// Experimental AC quant: enlarge the zero bin to (deadzone_pct/100)*step.
	// This is intentionally used only in bpred-rdo (tuning knob) to avoid
	// perturbing baseline encoders and tests.
	if (step <= 0) return 0;
	if (deadzone_pct == 0) deadzone_pct = 60;
	if (deadzone_pct > 99) deadzone_pct = 99;
	int v = (int)c;
	int sign = 1;
	if (v < 0) {
		sign = -1;
		v = -v;
	}
	// If |v| < deadzone_pct% of step => quantize to 0.
	if ((int64_t)v * 100 < (int64_t)step * (int64_t)deadzone_pct) return 0;
	const int q = (v + (step >> 1)) / step;
	const int r = sign * q;
	if (r < -32768) return (int16_t)-32768;
	if (r > 32767) return (int16_t)32767;
	return (int16_t)r;
}

static inline void rdo_quantize4x4_inplace(int16_t coeffs[16], int dc_step, int ac_step, int quant_mode, uint32_t ac_deadzone_pct) {
	if (!coeffs) return;
	coeffs[0] = rdo_quant_one(coeffs[0], dc_step);
#if defined(__ARM_NEON) && !defined(ENC_SCALAR_SSE)
	if (quant_mode) {
		// The low band has the smallest zero bin in both spectral modes.
		const unsigned minimum = quant_mode == 1 ? ac_deadzone_pct : 70 - ac_deadzone_pct;
		uint16x8_t lo = vreinterpretq_u16_s16(vabsq_s16(vld1q_s16(coeffs)));
		const uint16x8_t hi = vreinterpretq_u16_s16(vabsq_s16(vld1q_s16(coeffs + 8)));
		lo = vsetq_lane_u16(0, lo, 0);
		const unsigned peak = vmaxvq_u16(vmaxq_u16(lo, hi));
		if (minimum <= 99 && peak * 100u < (int64_t)ac_step * minimum) {
			const int16_t dc = coeffs[0];
			vst1q_s16(coeffs, vsetq_lane_s16(dc, vdupq_n_s16(0), 0));
			vst1q_s16(coeffs + 8, vdupq_n_s16(0));
			return;
		}
	}
#endif
	if (quant_mode == 2 || quant_mode == 3) {
		// Keep weak low-frequency structure, trading off the upper diagonals.
		for (int i = 1; i < 16; ++i) {
			const int band = i / 4 + i % 4;
			const unsigned threshold = band <= 2 ? 70 - ac_deadzone_pct :
			    band >= 4 && quant_mode != 3 ? 70 + ac_deadzone_pct : 70;
			coeffs[i] = rdo_quant_one_ac_deadzone_pct(coeffs[i], ac_step, threshold);
		}
	} else if (quant_mode == 1) {
		for (int i = 1; i < 16; ++i) coeffs[i] = rdo_quant_one_ac_deadzone_pct(coeffs[i], ac_step, ac_deadzone_pct);
	} else {
		for (int i = 1; i < 16; ++i) coeffs[i] = rdo_quant_one(coeffs[i], ac_step);
	}
}

static inline uint32_t rdo_coeff_mag_cost(int16_t c) {
	// Very cheap magnitude proxy: 1 + floor(log2(|c|)) for |c|>0, capped.
	// This tends to correlate better with actual token cost than nnz alone.
	int32_t v = (int32_t)c;
	uint32_t a = (v < 0) ? (uint32_t)(-v) : (uint32_t)v;
	if (a == 0) return 0;
	uint32_t cost = 1;
	if (a >= 2) cost += 1;
	if (a >= 4) cost += 1;
	if (a >= 8) cost += 1;
	if (a >= 16) cost += 1;
	if (a >= 32) cost += 1;
	return cost;
}

static inline uint32_t rdo_rate_proxy4x4(const int16_t coeff[16]) {
	uint32_t rate = 0;
	// DC tends to be more expensive/important.
	if (coeff[0] != 0) rate += 1;
	rate += rdo_coeff_mag_cost(coeff[0]);
	for (int i = 1; i < 16; ++i) {
		rate += rdo_coeff_mag_cost(coeff[i]);
	}
	return rate;
}

static inline uint32_t rdo_rate_from_token_bits_q8(uint32_t bits_q8) {
	// Convert Q8 bits to a small integer proxy.
	// Downscale by 8 to keep lambda tuning in-range.
	return (bits_q8 >> 11);
}

static inline uint32_t rdo_rate_from_mode_bits_q8(uint32_t bits_q8) {
	// Mode signaling costs are only a handful of bits. If we downscale them the same
	// way as coefficient token bits, they frequently quantize to zero and effectively
	// disappear from the rate term. Use a ceil(bits/8) mapping so they stay non-zero
	// but remain comparable in scale.
	const uint32_t bits = (bits_q8 >> 8);
	return (bits + 7u) >> 3;
}

static inline uint32_t rdo_bmode_signal_cost(Vp8BMode mode) {
	// Tiny fixed cost for signaling the 4x4 intra mode.
	// This is a proxy for the entropy-coded mode tree cost.
	// Kept deliberately small to avoid overpowering coeff magnitude costs.
	switch (mode) {
		case B_DC_PRED: return 0;
		case B_TM_PRED: return 1;
		case B_VE_PRED: return 1;
		case B_HE_PRED: return 1;
		default: return 2;
	}
}

static unsigned rdo_neighbor_bmode(const uint8_t* y_modes, const uint8_t* b_modes, size_t mb, unsigned subblock) {
	return y_modes[mb] == 4 ? b_modes[mb * 16u + subblock] : enc_vp8_keyframe_bmode_from_ymode(y_modes[mb]);
}

static inline uint32_t rdo_uv_mode_signal_cost(Vp8I16Mode mode) {
	// UV intra mode (same enum as I16 modes). Also entropy-coded in VP8.
	switch (mode) {
		case VP8_I16_DC_PRED: return 0;
		case VP8_I16_V_PRED: return 1;
		case VP8_I16_H_PRED: return 1;
		case VP8_I16_TM_PRED: return 1;
		default: return 1;
	}
}

static inline uint32_t rdo_ymode_signal_cost(uint8_t ymode) {
	// Tiny fixed cost for signaling the macroblock luma mode (I16 vs B_PRED).
	// 0..3 map to VP8_I16_{DC,V,H,TM}_PRED, and 4 is B_PRED in our y_modes array.
	// This is a cheap proxy for the entropy-coded y-mode tree cost.
	switch (ymode) {
		case 0: return 0; // I16 DC
		case 1: return 1; // I16 V
		case 2: return 1; // I16 H
		case 3: return 1; // I16 TM
		case 4: return 2; // B_PRED is typically more expensive than DC.
		default: return 2;
	}
}

static inline uint32_t rdo_lambda_from_qindex(uint8_t qindex, uint32_t mul, uint32_t div) {
	// Conservative lambda schedule. Grows with quantization strength.
	const uint32_t q = (uint32_t)qindex;
	uint32_t base = (q * q) / 24u + 4u;
	if (div == 0) div = 1;
	uint64_t scaled = (uint64_t)base * (uint64_t)mul;
	scaled = (scaled + (uint64_t)(div / 2u)) / (uint64_t)div;
	if (scaled > 0xFFFFFFFFull) return 0xFFFFFFFFu;
	return (uint32_t)scaled;
}

static inline uint32_t rdo_rate_weight_y2(uint32_t rate) {
	// In VP8, the I16 DC (Y2) block tends to have a disproportionate impact on
	// bit-cost. Our magnitude proxy underestimates this, so weight it slightly.
	return rate * 2u;
}

// 4x4 subblock predictor for B_PRED (keyframe), matching RFC 6386 reference code.
// A points to the above row with A[-1] valid (top-left), and A[0..7] valid.
static void bpred4x4(uint8_t out[16], const uint8_t* A, const uint8_t* L, Vp8BMode mode) {
	vp8_bpred4x4(out, 4, A, L, (uint8_t)mode);
}

static void pred16x16_dc(uint8_t dst[16 * 16], const uint8_t* A16, const uint8_t* L16, int have_above, int have_left) {
	uint8_t top[16];
	uint8_t left[16];
	const uint8_t* top_ptr = NULL;
	const uint8_t* left_ptr = NULL;
	if (have_above && A16) {
		memcpy(top, A16, 16);
		top_ptr = top;
	}
	if (have_left && L16) {
		memcpy(left, L16, 16);
		left_ptr = left;
	}
	uint8_t v = dc_value(left_ptr, top_ptr, 16, 16, 5);
	for (int i = 0; i < 16 * 16; i++) dst[i] = v;
}

static void pred16x16_v(uint8_t dst[16 * 16], const uint8_t* A16, int have_above, uint8_t above_oob) {
	for (int r = 0; r < 16; r++) {
		for (int c = 0; c < 16; c++) dst[r * 16 + c] = have_above ? A16[c] : above_oob;
	}
}

static void pred16x16_h(uint8_t dst[16 * 16], const uint8_t* L16, int have_left, uint8_t left_oob) {
	for (int r = 0; r < 16; r++) {
		uint8_t v = have_left ? L16[r] : left_oob;
		for (int c = 0; c < 16; c++) dst[r * 16 + c] = v;
	}
}

static void pred16x16_tm(uint8_t dst[16 * 16],
	                     const uint8_t* A16,
	                     const uint8_t* L16,
	                     int have_above,
	                     int have_left,
	                     uint8_t above_oob,
	                     uint8_t left_oob,
	                     uint8_t above_left) {
	uint8_t P;
	if (have_above && have_left) {
		P = above_left;
	} else if (!have_above && have_left) {
		P = above_oob;
	} else if (have_above && !have_left) {
		P = left_oob;
	} else {
		P = above_oob;
	}
	for (int r = 0; r < 16; r++) {
		uint8_t Lv = have_left ? L16[r] : left_oob;
		for (int c = 0; c < 16; c++) {
			uint8_t Av = have_above ? A16[c] : above_oob;
			dst[r * 16 + c] = clamp255_i32((int32_t)Lv + (int32_t)Av - (int32_t)P);
		}
	}
}

static void pred16x16_build(uint8_t dst[16 * 16],
	                     Vp8I16Mode mode,
	                     const uint8_t* A16,
	                     const uint8_t* L16,
	                     int have_above,
	                     int have_left,
	                     uint8_t above_oob,
	                     uint8_t left_oob,
	                     uint8_t above_left) {
	switch (mode) {
		case VP8_I16_DC_PRED: pred16x16_dc(dst, A16, L16, have_above, have_left); return;
		case VP8_I16_V_PRED: pred16x16_v(dst, A16, have_above, above_oob); return;
		case VP8_I16_H_PRED: pred16x16_h(dst, L16, have_left, left_oob); return;
		case VP8_I16_TM_PRED: pred16x16_tm(dst, A16, L16, have_above, have_left, above_oob, left_oob, above_left); return;
		default: pred16x16_dc(dst, A16, L16, have_above, have_left); return;
	}
}

static uint32_t sse16x16_src_vs_pred(const EncYuv420Image* yuv,
	                                uint32_t w,
	                                uint32_t h,
	                                uint32_t x0,
	                                uint32_t y0,
	                                const uint8_t pred[16 * 16]) {
	uint32_t sse = 0;
	for (uint32_t dy = 0; dy < 16; dy++) {
		for (uint32_t dx = 0; dx < 16; dx++) {
			uint8_t s = load_clamped(yuv->y, yuv->y_stride, w, h, x0 + dx, y0 + dy);
			uint8_t p = pred[(dy * 16u) + dx];
			int d = (int)s - (int)p;
			sse += (uint32_t)(d * d);
		}
	}
	return sse;
}

static void pred16_fill4x4(uint8_t out4x4[16], const uint8_t pred16[16 * 16], uint32_t bx, uint32_t by) {
	for (uint32_t dy = 0; dy < 4; dy++) {
		for (uint32_t dx = 0; dx < 4; dx++) {
			out4x4[dy * 4 + dx] = pred16[(by + dy) * 16u + (bx + dx)];
		}
	}
}

static void pred8_fill4x4(uint8_t out4x4[16], const uint8_t pred8[8 * 8], uint32_t bx, uint32_t by) {
	for (uint32_t dy = 0; dy < 4; dy++) {
		for (uint32_t dx = 0; dx < 4; dx++) {
			out4x4[dy * 4 + dx] = pred8[(by + dy) * 8u + (bx + dx)];
		}
	}
}

static void pred8x8_dc(uint8_t dst[8 * 8], const uint8_t* A8, const uint8_t* L8, int have_above, int have_left) {
	uint8_t top[8];
	uint8_t left[8];
	const uint8_t* top_ptr = NULL;
	const uint8_t* left_ptr = NULL;
	if (have_above && A8) {
		memcpy(top, A8, 8);
		top_ptr = top;
	}
	if (have_left && L8) {
		memcpy(left, L8, 8);
		left_ptr = left;
	}
	uint8_t v = dc_value(left_ptr, top_ptr, 8, 8, 4);
	for (int i = 0; i < 8 * 8; i++) dst[i] = v;
}

static void pred8x8_v(uint8_t dst[8 * 8], const uint8_t* A8, int have_above, uint8_t above_oob) {
	for (int r = 0; r < 8; r++) {
		for (int c = 0; c < 8; c++) dst[r * 8 + c] = have_above ? A8[c] : above_oob;
	}
}

static void pred8x8_h(uint8_t dst[8 * 8], const uint8_t* L8, int have_left, uint8_t left_oob) {
	for (int r = 0; r < 8; r++) {
		uint8_t v = have_left ? L8[r] : left_oob;
		for (int c = 0; c < 8; c++) dst[r * 8 + c] = v;
	}
}

static void pred8x8_tm(uint8_t dst[8 * 8],
	                  const uint8_t* A8,
	                  const uint8_t* L8,
	                  int have_above,
	                  int have_left,
	                  uint8_t above_oob,
	                  uint8_t left_oob,
	                  uint8_t above_left) {
	uint8_t P;
	if (have_above && have_left) {
		P = above_left;
	} else if (!have_above && have_left) {
		P = above_oob;
	} else if (have_above && !have_left) {
		P = left_oob;
	} else {
		P = above_oob;
	}
	for (int r = 0; r < 8; r++) {
		uint8_t Lv = have_left ? L8[r] : left_oob;
		for (int c = 0; c < 8; c++) {
			uint8_t Av = have_above ? A8[c] : above_oob;
			dst[r * 8 + c] = clamp255_i32((int32_t)Lv + (int32_t)Av - (int32_t)P);
		}
	}
}

static void pred8x8_build(uint8_t dst[8 * 8],
	                   Vp8I16Mode mode,
	                   const uint8_t* A8,
	                   const uint8_t* L8,
	                   int have_above,
	                   int have_left,
	                   uint8_t above_oob,
	                   uint8_t left_oob,
	                   uint8_t above_left) {
	switch (mode) {
		case VP8_I16_DC_PRED: pred8x8_dc(dst, A8, L8, have_above, have_left); return;
		case VP8_I16_V_PRED: pred8x8_v(dst, A8, have_above, above_oob); return;
		case VP8_I16_H_PRED: pred8x8_h(dst, L8, have_left, left_oob); return;
		case VP8_I16_TM_PRED: pred8x8_tm(dst, A8, L8, have_above, have_left, above_oob, left_oob, above_left); return;
		default: pred8x8_dc(dst, A8, L8, have_above, have_left); return;
	}
}

static uint32_t sse8x8_plane_src_vs_pred(const uint8_t* src,
	                                   uint32_t src_stride,
	                                   uint32_t w,
	                                   uint32_t h,
	                                   uint32_t x0,
	                                   uint32_t y0,
	                                   const uint8_t pred[8 * 8]) {
	uint32_t sse = 0;
	for (uint32_t dy = 0; dy < 8; dy++) {
		for (uint32_t dx = 0; dx < 8; dx++) {
			uint8_t s = load_clamped(src, src_stride, w, h, x0 + dx, y0 + dy);
			uint8_t p = pred[(dy * 8u) + dx];
			int d = (int)s - (int)p;
			sse += (uint32_t)(d * d);
		}
	}
	return sse;
}

static uint8_t dc_value(const uint8_t* left, const uint8_t* top, int size, int round, int shift) {
	int dc = 0;
	if (top) {
		for (int j = 0; j < size; ++j) dc += top[j];
		if (left) {
			for (int j = 0; j < size; ++j) dc += left[j];
		} else {
			dc += dc;
		}
		dc = (dc + round) >> shift;
	} else if (left) {
		for (int j = 0; j < size; ++j) dc += left[j];
		dc += dc;
		dc = (dc + round) >> shift;
	} else {
		dc = 0x80;
	}
	if (dc < 0) dc = 0;
	if (dc > 255) dc = 255;
	return (uint8_t)dc;
}

static uint8_t load_clamped(const uint8_t* plane, uint32_t stride, uint32_t w, uint32_t h, uint32_t x, uint32_t y) {
	if (w == 0 || h == 0) return 0;
	if (x >= w) x = w - 1;
	if (y >= h) y = h - 1;
	return plane[(size_t)y * (size_t)stride + (size_t)x];
}

static void fill4x4_clamped(uint8_t out4x4[16],
                           const uint8_t* plane,
                           uint32_t stride,
                           uint32_t w,
                           uint32_t h,
                           uint32_t x0,
                           uint32_t y0) {
	for (uint32_t dy = 0; dy < 4; dy++) {
		for (uint32_t dx = 0; dx < 4; dx++) {
			out4x4[dy * 4 + dx] = load_clamped(plane, stride, w, h, x0 + dx, y0 + dy);
		}
	}
}

static void fill4x4_const(uint8_t out4x4[16], uint8_t v) {
	for (int i = 0; i < 16; i++) out4x4[i] = v;
}

static void dequant4x4_inplace(int16_t coeffs[16], int dc_step, int ac_step);
static void dequant_i16_luma(const int16_t coeffs[16], int16_t y2_dc, int ac_step, int16_t out[16]);
static void inv_wht4x4(const int16_t* input, int16_t* output);
static void inv_dct4x4(const int16_t* input, int16_t* output);

static uint32_t sad4x4_u8(const uint8_t a[16], const uint8_t b[16]) {
	uint32_t sad = 0;
	for (int i = 0; i < 16; i++) {
		int d = (int)a[i] - (int)b[i];
		sad += (uint32_t)(d < 0 ? -d : d);
	}
	return sad;
}

#if defined(__ARM_NEON) && !defined(ENC_SCALAR_SSE)
static inline uint8x16_t reconstruction_error(const uint8_t src4[16], const uint8_t pred4[16],
                                             const int16_t res[16], int shift) {
	const uint8x16_t p = vld1q_u8(pred4);
	const int16x8_t offset = vdupq_n_s16((int16_t)shift);
	const int16x8_t lo = vaddq_s16(offset, vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(p))));
	const int16x8_t hi = vaddq_s16(offset, vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(p))));
	const uint8x16_t r = vcombine_u8(vqmovun_s16(vqaddq_s16(lo, vld1q_s16(res))),
	                                vqmovun_s16(vqaddq_s16(hi, vld1q_s16(res + 8))));
	return vabdq_u8(r, vld1q_u8(src4));
}
#endif

static uint32_t sse4x4_src_vs_recon(const uint8_t src4[16], const uint8_t pred4[16], const int16_t res[16]) {
#if defined(__ARM_NEON) && !defined(ENC_SCALAR_SSE)
	const uint8x16_t d = reconstruction_error(src4, pred4, res, 0);
	return vaddlvq_u16(vmull_u8(vget_low_u8(d), vget_low_u8(d))) +
	       vaddlvq_u16(vmull_u8(vget_high_u8(d), vget_high_u8(d)));
#else
	uint32_t sse = 0;
	for (int i = 0; i < 16; i++) {
		int32_t v = (int32_t)pred4[i] + (int32_t)res[i];
		uint8_t r = clamp255_i32(v);
		int d = (int)src4[i] - (int)r;
		sse += (uint32_t)(d * d);
	}
	return sse;
#endif
}

static uint32_t sse4x4_boundary_shifted(const uint8_t src4[16], const uint8_t pred4[16],
                                       const int16_t res[16], int shift) {
	// Weight pixels that feed future predictors (right column, bottom row).
#if defined(__ARM_NEON) && !defined(ENC_SCALAR_SSE)
	const uint8x16_t d = reconstruction_error(src4, pred4, res, shift);
	const uint16x8_t lo = vmull_u8(vget_low_u8(d), vget_low_u8(d));
	const uint16x8_t hi = vmull_u8(vget_high_u8(d), vget_high_u8(d));
	const uint16x4_t weights = {1, 1, 1, 2};
	uint32x4_t sum = vmull_u16(vget_low_u16(lo), weights);
	sum = vmlal_u16(sum, vget_high_u16(lo), weights);
	sum = vmlal_u16(sum, vget_low_u16(hi), weights);
	return vaddvq_u32(vmlal_u16(sum, vget_high_u16(hi), vadd_u16(weights, vdup_n_u16(1))));
#else
	uint32_t sse = 0;
	for (int y = 0; y < 4; y++) {
		for (int x = 0; x < 4; x++) {
			const int i = y * 4 + x;
			int32_t v = pred4[i] + res[i] + shift;
			uint8_t r = clamp255_i32(v);
			int d = (int)src4[i] - (int)r;
			uint32_t w = 1;
			if (x == 3) w += 1;
			if (y == 3) w += 1;
			sse += w * (uint32_t)(d * d);
		}
	}
	return sse;
#endif
}

static inline int magnitude_i16(int16_t value) {
	return value < 0 ? -(int)value : value;
}

static uint32_t satd4x4_src_vs_pred(const uint8_t src4[16], const uint8_t pred4[16]) {
	// 4x4 Hadamard SATD on the residual (src - pred). Used only for candidate ranking.
	int16_t r[16];
	for (int i = 0; i < 16; i++) r[i] = (int16_t)((int)src4[i] - (int)pred4[i]);

	int32_t tmp[16];
	for (int y = 0; y < 4; y++) {
		const int o = y * 4;
		const int32_t a0 = (int32_t)r[o + 0] + (int32_t)r[o + 3];
		const int32_t a1 = (int32_t)r[o + 1] + (int32_t)r[o + 2];
		const int32_t a2 = (int32_t)r[o + 1] - (int32_t)r[o + 2];
		const int32_t a3 = (int32_t)r[o + 0] - (int32_t)r[o + 3];
		tmp[o + 0] = a0 + a1;
		tmp[o + 1] = a3 + a2;
		tmp[o + 2] = a0 - a1;
		tmp[o + 3] = a3 - a2;
	}

	uint32_t sum = 0;
	for (int x = 0; x < 4; x++) {
		const int32_t b0 = tmp[0 * 4 + x] + tmp[3 * 4 + x];
		const int32_t b1 = tmp[1 * 4 + x] + tmp[2 * 4 + x];
		const int32_t b2 = tmp[1 * 4 + x] - tmp[2 * 4 + x];
		const int32_t b3 = tmp[0 * 4 + x] - tmp[3 * 4 + x];
		const int32_t t0 = b0 + b1;
		const int32_t t1 = b3 + b2;
		const int32_t t2 = b0 - b1;
		const int32_t t3 = b3 - b2;
		const int32_t v[4] = {t0, t1, t2, t3};
		for (int k = 0; k < 4; k++) {
			int32_t a = v[k];
			if (a < 0) a = -a;
			sum += (uint32_t)a;
		}
	}

	// Scaling isn't important for ranking; keep it small-ish.
	return (sum + 1u) >> 1;
}

static void bpred_above(const EncVp8ReconPlanes* recon, uint32_t sx, uint32_t sy, uint32_t x0,
                         uint32_t y0, unsigned column, uint8_t a[9]) {
	a[0] = sy == 0 ? 127 : sx == 0 ? 129 : recon->y[(size_t)(sy - 1) * recon->y_stride + sx - 1];
	for (unsigned i = 0; i < 8; i++) {
		const int edge = column == 3 && i >= 4;
		if (!sy || (edge && !y0)) {
			a[i + 1] = 127;
		} else {
			const uint32_t row = (edge ? y0 : sy) - 1;
			uint32_t col = edge ? x0 + 12u + i : sx + i;
			const uint32_t limit = recon->mb_cols * 16;
			if (col >= limit) col = limit - 1;
			a[i + 1] = recon->y[(size_t)row * recon->y_stride + col];
		}
	}
}

// Small trellis: tweak quantized DC by a couple of steps to reduce SSE.
// This helps reduce systematic luma bias (visible as banding) in heavily
// quantized textured areas.
static void refine_dc_quant4x4(int16_t coeff[16], int dc_step, int ac_step,
                               const uint8_t src4[16], const uint8_t pred4[16], int16_t res[16]) {
	const int16_t base_dc = coeff[0];
	int16_t deq[16];
	memcpy(deq, coeff, sizeof(deq));
	dequant4x4_inplace(deq, dc_step, ac_step);
	int has_ac = 0;
	for (int i = 1; i < 16; i++) has_ac |= deq[i] != 0;

	if (has_ac) inv_dct4x4(deq, res);
	else vp8_inv_dct4x4_dc_only(deq[0], res);
	const uint32_t base_sse = sse4x4_boundary_shifted(src4, pred4, res, 0);
	if (base_sse <= 64u) return;
	uint32_t best_sse = base_sse - 64u;
	const int16_t dequant_dc = deq[0];
	// A multiple of eight is an exact output shift if column zero cannot wrap.
	// Each first-pass output is bounded by the sum below (odd terms use < 2x).
	const int shift_trials = !has_ac || (!(dc_step & 7) &&
	    magnitude_i16(deq[0]) + magnitude_i16(deq[8]) +
	    2 * (magnitude_i16(deq[4]) + magnitude_i16(deq[12])) + dc_step + 2 <= INT16_MAX);
	int best_shift = 0;
	for (int delta = -1; delta <= 1; delta += 2) {
		const int dc = base_dc + delta;
		if (dc < INT16_MIN || dc > INT16_MAX) continue;
		deq[0] = (int16_t)(dc * dc_step);
		int16_t trial[16];
		if (shift_trials) {
			const int shift = has_ac ? ((int)deq[0] - dequant_dc) / 8 :
			                  (((int)deq[0] + 4) >> 3) - res[0];
			const uint32_t sse = sse4x4_boundary_shifted(src4, pred4, res, shift);
			if (sse < best_sse) {
				best_sse = sse;
				coeff[0] = (int16_t)dc;
				best_shift = shift;
			}
		} else {
			inv_dct4x4(deq, trial);
			const uint32_t sse = sse4x4_boundary_shifted(src4, pred4, trial, 0);
			if (sse < best_sse) {
				best_sse = sse;
				coeff[0] = (int16_t)dc;
				memcpy(res, trial, sizeof(trial));
			}
		}
	}
	if (best_shift) for (int i = 0; i < 16; i++) res[i] = (int16_t)(res[i] + best_shift);
}

typedef struct {
	const uint8_t (*probs)[8][3][11];
	EncProfile* sample;
	uint32_t lambda;
	int dc_step, ac_step, quant_dc, quant_ac, quant_mode;
	uint32_t deadzone;
	int use_entropy_rate;
	int fractional, texture, frequency, weight, peak;
} EncBpredSearch;

typedef struct {
	uint32_t cost, distortion;
	Vp8BMode mode;
	int16_t coeff[16], res[16];
	uint8_t pred[16], has;
} EncBpredCandidate;

// Compare horizontal and vertical Haar detail magnitudes, not their signs.
static uint32_t texture_error(const uint8_t src[16], const uint8_t pred[16], const int16_t res[16]) {
	uint8_t rec[16];
	for (int i = 0; i < 16; i++) rec[i] = clamp255_i32(pred[i] + res[i]);
	uint32_t sum = 0;
	for (int i = 0; i < 16; i++) {
		const int j = i ^ 1, k = i ^ 4;
		const int h = magnitude_i16(src[i] - src[j]) - magnitude_i16(rec[i] - rec[j]);
		const int v = magnitude_i16(src[i] - src[k]) - magnitude_i16(rec[i] - rec[k]);
		sum += (uint32_t)(h * h + v * v);
	}
	return sum / 2;
}

// Transform the clipped pixels so I16 includes the actual reconstructed Y2 DC.
static uint32_t frequency_error(const uint8_t src[16], const uint8_t pred[16], const int16_t res[16],
                                int mode, int weight) {
	uint8_t rec[16];
	int16_t a[16], b[16];
	for (int i = 0; i < 16; i++) rec[i] = clamp255_i32(pred[i] + res[i]);
	if (mode == 2) {
		static const uint8_t zero[16] = {0};
		enc_vp8_ftransform4x4(src, 4, zero, 4, a);
		enc_vp8_ftransform4x4(rec, 4, zero, 4, b);
	} else {
		enc_vp8_ftransform4x4(src, 4, rec, 4, a);
	}
	uint32_t sum = 0;
	for (int i = 0; i < 16; i++) {
		const int d = mode == 2 ? (int)magnitude_i16(a[i]) - (int)magnitude_i16(b[i]) : a[i];
		const unsigned band = !i ? 4 : (i / 4 + i % 4 <= 2 ? 2 : 1);
		sum += band * (unsigned)(d * d);
	}
	return (uint32_t)(((uint64_t)sum * weight) >> 10);
}

static uint32_t rate_penalty(uint32_t lambda, uint32_t q8, int fractional) {
	if (!fractional) return lambda * rdo_rate_from_token_bits_q8(q8);
	const uint64_t cost = ((uint64_t)lambda * q8 + 1024) >> 11;
	return cost > UINT32_MAX ? UINT32_MAX : (uint32_t)cost;
}

static void reconstruct_uv(uint8_t* dst, uint32_t stride, const uint8_t pred[64],
                           int16_t coeff[4][16], const EncVp8QuantFactors* qf) {
	for (unsigned n = 0; n < 4; n++) {
		const int16_t* block = coeff[n];
		int16_t res[16];
		int has_ac = 0;
		for (unsigned i = 1; i < 16; i++) has_ac |= block[i] != 0;
		if (has_ac) {
			int16_t deq[16];
			for (unsigned i = 0; i < 16; i++) deq[i] = block[i];
			dequant4x4_inplace(deq, qf->uv_dc, qf->uv_ac);
			inv_dct4x4(deq, res);
		} else {
			vp8_inv_dct4x4_dc_only((int16_t)(block[0] * qf->uv_dc), res);
		}
		const unsigned bx = (n & 1) * 4, by = (n >> 1) * 4;
		for (unsigned dy = 0; dy < 4; dy++) {
			uint8_t* row = dst + (by + dy) * stride + bx;
			for (unsigned dx = 0; dx < 4; dx++)
				row[dx] = clamp255_i32(pred[(by + dy) * 8 + bx + dx] + res[dy * 4 + dx]);
		}
	}
}

// Simulate internal edges on scratch pixels only. Later macroblocks must
// still predict from unfiltered reconstruction, not the display image.
static uint32_t display_error(const EncBpredRdoTuning* tuning, const uint8_t* input, unsigned stride,
                              const uint8_t* luma, unsigned y_stride, const uint8_t* u, const uint8_t* v,
                              unsigned width, unsigned height) {
	uint8_t y[256], rgb[16 * 3 * 2];
	for (unsigned i = 0; i < height; i++) memcpy(y + i * width, luma + i * y_stride, width);
	enc_vp8_filter_internal(y, width, height, tuning->score_filter_level);
	uint32_t error = 0;
	for (unsigned row = 0; row < height;) {
		const int pair = row && row + 1 < height;
		const unsigned a = row / 2 * 8, b = pair ? a + 8 : a;
		const uint8_t* line = y + row * width;
		vp8_upsample_rgb_line_pair(line, pair ? line + width : NULL, u + a, v + a, u + b, v + b,
		                           rgb, pair ? rgb + 48 : NULL, width);
		for (int j = 0; j <= pair; j++) {
			const uint8_t* src = input + (row + j) * stride;
			for (unsigned x = 0; x < width; x++) {
				for (unsigned c = 0; c < 3; c++) {
					const int d = src[x * tuning->rgb_channels + c] - rgb[j * 48 + 3 * x + c];
					error += d * d;
				}
			}
		}
		row += pair ? 2 : 1;
	}
	return error / 4; // Three channels, with studio-range luma expanded to RGB.
}

static uint32_t peak_error(const uint8_t src[16], const uint8_t pred[16], const int16_t res[16]) {
	int peak = 12;
	for (int i = 0; i < 16; i++) {
		const int error = magnitude_i16(src[i] - clamp255_i32(pred[i] + res[i]));
		if (error > peak) peak = error;
	}
	return 4u * (peak - 12) * (peak - 12);
}

static inline int bpred_candidate(const EncBpredSearch* search, const uint8_t src[16], const uint8_t a[9],
                           const uint8_t left[4], const uint16_t* mode_bits, unsigned left_has,
                           unsigned above_has, Vp8BMode mode, uint32_t cutoff, EncBpredCandidate* cand,
                           const EncBpredCandidate* incumbent) {
	EncProfile* sample = search->sample;
	const uint32_t lambda = search->lambda;
	const uint32_t signal = mode_bits ? (uint32_t)(((uint64_t)lambda * mode_bits[mode]) >> 11) :
	                        lambda * rdo_bmode_signal_cost(mode);
	// The incumbent wins ties. Traces use an unlimited cutoff to score every mode.
	if (mode_bits && lambda < (1u << 19) && signal >= cutoff) {
		if (sample) sample->skipped_modes++;
		return 0;
	}
	uint64_t start = enc_profile_start(sample != NULL);
	bpred4x4(cand->pred, a + 1, left, mode);
	if (incumbent && mode > incumbent->mode && mode_bits[mode] >= mode_bits[incumbent->mode] &&
	    !memcmp(cand->pred, incumbent->pred, 16)) {
		if (sample) sample->skipped_modes++;
		return 0;
	}
	enc_vp8_ftransform4x4(src, 4, cand->pred, 4, cand->coeff);
	rdo_quantize4x4_inplace(cand->coeff, search->quant_dc, search->quant_ac,
	                       search->quant_mode, search->deadzone);
	ENC_PROFILE_ADD(sample, sample_forward_ns, start);
	start = enc_profile_start(sample != NULL);
	const int16_t initial_dc = cand->coeff[0];
	refine_dc_quant4x4(cand->coeff, search->dc_step, search->ac_step, src, cand->pred, cand->res);
	if (sample) {
		sample->candidates++;
		sample->dc_changes += initial_dc != cand->coeff[0];
	}
	ENC_PROFILE_ADD(sample, sample_dc_ns, start);
	uint32_t sse = sse4x4_src_vs_recon(src, cand->pred, cand->res);
	if (search->frequency && lambda < (1u << 19) && sse + signal >= cutoff) {
		if (sample) sample->pruned++;
		return 0;
	}
	if (search->texture) sse += texture_error(src, cand->pred, cand->res) * search->texture / 16;
	if (search->peak) sse += peak_error(src, cand->pred, cand->res);
	if (search->frequency) sse += frequency_error(src, cand->pred, cand->res, search->frequency, search->weight);
	cand->distortion = sse;
	// Each coefficient contributes fewer than 32 decisions of at most 8 bits;
	// the scaled total is below 4096. Avoid pruning if a custom lambda can wrap.
	if (lambda < (1u << 19) && sse + signal >= cutoff) {
		if (sample) sample->pruned++;
		return 0;
	}
	start = enc_profile_start(sample != NULL);
	uint32_t rate;
	cand->has = 0;
	if (search->use_entropy_rate) {
		rate = rate_penalty(lambda, enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
		    3, 0, (uint8_t)left_has, (uint8_t)above_has, cand->coeff, &cand->has, search->probs), search->fractional);
	} else {
		rate = lambda * rdo_rate_proxy4x4(cand->coeff);
		for (int i = 0; i < 16; i++) cand->has |= (uint8_t)(cand->coeff[i] != 0);
	}
	ENC_PROFILE_ADD(sample, sample_rate_ns, start);
	cand->mode = mode;
	cand->cost = sse + signal + rate;
	return 1;
}

static uint64_t lookahead_cost(const EncBpredSearch* search, const EncBpredCandidate* branch,
                               const uint8_t next[16], const uint8_t above[9], const uint16_t* bits,
                               unsigned above_has, const EncBpredRdoTuning* tuning, const uint8_t* input,
                               unsigned stride, const uint8_t* u, const uint8_t* v) {
	uint8_t left[4];
	for (unsigned y = 0; y < 4; y++) {
		const unsigned p = 4 * y + 3;
		left[y] = clamp255_i32(branch->pred[p] + branch->res[p]);
	}
	uint32_t next_cost = UINT32_MAX;
	EncBpredCandidate neighbour = {0};
	for (Vp8BMode m = B_DC_PRED; m <= B_HU_PRED; m++) {
		EncBpredCandidate trial;
		if (bpred_candidate(search, next, above, left, bits, branch->has, above_has, m, next_cost, &trial, NULL) &&
		    trial.cost < next_cost) {
			next_cost = trial.cost;
			if (input) neighbour = trial;
		}
	}
	uint64_t pair = (uint64_t)branch->cost + next_cost;
	if (!input || next_cost == UINT32_MAX) return pair;
	uint8_t tile[32];
	for (unsigned k = 0; k < 16; k++) {
		const unsigned pos = k / 4 * 8 + k % 4;
		tile[pos] = clamp255_i32(branch->pred[k] + branch->res[k]);
		tile[pos + 4] = clamp255_i32(neighbour.pred[k] + neighbour.res[k]);
	}
	return pair - branch->distortion - neighbour.distortion + display_error(tuning, input, stride, tile, 8, u, v, 8, 4);
}

static void keep_bpred_candidate(EncBpredCandidate* best, unsigned width, unsigned* count,
                                 const EncBpredCandidate* candidate) {
	unsigned pos = *count;
	while (pos && best[pos - 1].cost > candidate->cost) {
		if (pos < width) best[pos] = best[pos - 1];
		pos--;
	}
	if (pos < width) {
		best[pos] = *candidate;
		if (*count < width) (*count)++;
	}
}

typedef struct {
	uint32_t cost[10], distortion[10], estimated[10], replay[10], signal[10], next_range[10];
	unsigned adaptive_trials;
} CandidateTrace;

static int trace_bpred_costs(const uint32_t satd[10], const CandidateTrace* t,
                            uint32_t mb, uint32_t block, unsigned pass, uint32_t qindex,
                            unsigned left, unsigned above, uint32_t lambda, unsigned winner) {
	char line[69 * 11];
	char* cursor = line;
	const uint32_t prefix[] = {pass, mb, block, qindex};
	const uint32_t* columns[] = {satd, t->cost, t->distortion, t->estimated, t->replay, t->signal};
	const uint32_t suffix[] = {left, above, lambda, winner, t->adaptive_trials};
	for (unsigned i = 0; i < 69; i++) {
		uint32_t value = i < 4 ? prefix[i] : i < 64 ? columns[(i - 4) / 10][(i - 4) % 10] : suffix[i - 64];
		char digits[10];
		unsigned n = 0;
		do {
			digits[n++] = (char)('0' + value % 10);
			value /= 10;
		} while (value);
		while (n) *cursor++ = digits[--n];
		*cursor++ = i == 68 ? '\n' : ',';
	}
	return os_write_all(OS_STDERR, line, (size_t)(cursor - line));
}

static int try_ac_trellis(int16_t coeff[16], const uint8_t src[16], const uint8_t pred[16],
                          int dc_step, int ac_step, int plane, int16_t y2_dc,
                          uint8_t left_has, uint8_t above_has, uint32_t lambda,
                          const uint8_t probs[4][8][3][11], const int16_t* original_res,
                          int16_t residual[16], int flags) {
	if (flags & ENC_TRELLIS_FAST) {
		unsigned ac = 0;
		for (int i = 1; i < 16; i++) ac += coeff[i] != 0;
		if (ac < 2) return 0;
	}
	const int first = plane == 0;
	int16_t trial[16], original[16];
	memcpy(trial, coeff, sizeof(trial));
	enc_vp8_ftransform4x4(src, 4, pred, 4, original);
	enc_vp8_trellis(trial, original, flags & ENC_TRELLIS_DC ? dc_step : 0, ac_step,
	                plane, first, left_has, above_has, lambda, probs);
	if (memcmp(trial, coeff, sizeof(trial)) == 0) return 0;
	const uint32_t old_bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    plane, first, left_has, above_has, coeff, NULL, probs);
	const uint32_t new_bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    plane, first, left_has, above_has, trial, NULL, probs);
	if (new_bits > old_bits) return 0;

	int16_t deq[16], before[16], after[16];
	for (int i = 0; i < 2; i++) {
		if (i == 0 && original_res) continue;
		const int16_t* block = i == 0 ? coeff : trial;
		if (first) dequant_i16_luma(block, y2_dc, ac_step, deq);
		else {
			memcpy(deq, block, sizeof(deq));
			dequant4x4_inplace(deq, dc_step, ac_step);
		}
		inv_dct4x4(deq, i == 0 ? before : after);
	}
	const int16_t* baseline = original_res ? original_res : before;
	if (sse4x4_src_vs_recon(src, pred, after) > sse4x4_src_vs_recon(src, pred, baseline) ||
	    sse4x4_boundary_shifted(src, pred, after, 0) > sse4x4_boundary_shifted(src, pred, baseline, 0)) return 0;
	memcpy(coeff, trial, sizeof(trial));
	if (residual) memcpy(residual, after, sizeof(after));
	return 1;
}

// Test the correction against the actual predictor and segment steps. A
// change must repay its error on the original plane as well as help the target.
static void try_chroma_target(const uint8_t* target, const EncYuv420Image* im, unsigned x, unsigned y,
                              const uint8_t src[16], const uint8_t pred[16], const EncVp8QuantFactors* quant,
                              const EncVp8QuantFactors* qf, int mode, unsigned deadzone,
                              int16_t coeff[16], int16_t res[16]) {
	uint8_t corrected[16];
	fill4x4_clamped(corrected, target, im->uv_stride, (im->width + 1) / 2, (im->height + 1) / 2, x, y);
	if (!memcmp(corrected, src, sizeof(corrected))) return;
	int16_t trial[16], after[16];
	enc_vp8_ftransform4x4(corrected, 4, pred, 4, trial);
	rdo_quantize4x4_inplace(trial, quant->uv_dc, quant->uv_ac, mode, deadzone);
	refine_dc_quant4x4(trial, qf->uv_dc, qf->uv_ac, corrected, pred, after);
	if (!memcmp(trial, coeff, sizeof(trial))) return;
	const uint32_t before = sse4x4_src_vs_recon(corrected, pred, res);
	const uint32_t candidate = sse4x4_src_vs_recon(corrected, pred, after);
	if (candidate >= before || candidate + sse4x4_src_vs_recon(src, pred, after) >=
	    before + sse4x4_src_vs_recon(src, pred, res)) return;
	memcpy(coeff, trial, sizeof(trial));
	memcpy(res, after, sizeof(after));
}

// Retry the largest discarded AC before committing the predictor to its neighbours.
static void retry_peak(EncBpredCandidate* best, const EncBpredSearch* search, const uint8_t src[16],
                       unsigned left, unsigned above) {
	const uint32_t penalty = peak_error(src, best->pred, best->res);
	if (!penalty) return;
	int16_t trial[16], after[16];
	enc_vp8_ftransform4x4(src, 4, best->pred, 4, trial);
	int index = 0;
	for (int i = 1; i < 16; i++) {
		if (!best->coeff[i] && (!index || magnitude_i16(trial[i]) > magnitude_i16(trial[index]))) index = i;
	}
	if (!index || 3 * magnitude_i16(trial[index]) < search->ac_step) return;
	const int sign = trial[index] < 0 ? -1 : 1;
	memcpy(trial, best->coeff, sizeof(trial));
	trial[index] = sign;
	refine_dc_quant4x4(trial, search->dc_step, search->ac_step, src, best->pred, after);
	const uint32_t next = peak_error(src, best->pred, after);
	if (next >= penalty) return;
	const uint32_t old_bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    3, 0, left, above, best->coeff, NULL, search->probs);
	const uint32_t new_bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    3, 0, left, above, trial, NULL, search->probs);
	const uint32_t distortion = next + sse4x4_src_vs_recon(src, best->pred, after);
	const uint32_t cost = distortion + rate_penalty(search->lambda, new_bits, 1);
	const uint32_t previous = best->distortion + rate_penalty(search->lambda, old_bits, 1);
	if (cost >= previous) return;
	best->cost -= previous - cost;
	memcpy(best->coeff, trial, sizeof(trial));
	memcpy(best->res, after, sizeof(after));
	best->distortion = distortion;
	best->has = 1;
}

// A mixed-edge predictor can lose its last AC when a neighbour shifts by
// one level. Retry only the largest integer magnitude inside the zero bin.
static void retain_low_ac(EncBpredCandidate* best, const EncBpredSearch* search, const uint8_t src[16],
                          unsigned left, unsigned above) {
	if (best->mode != B_RD_PRED && best->mode != B_VR_PRED &&
	    best->mode != B_HD_PRED && best->mode != B_TM_PRED) return;
	if (!best->coeff[0] || enc_vp8_last_ac(best->coeff)) return;
	int16_t original[16];
	enc_vp8_ftransform4x4(src, 4, best->pred, 4, original);
	const int threshold = ((int)search->deadzone * search->quant_ac - 1) / 100;
	if (threshold <= 0 || (magnitude_i16(original[1]) != threshold &&
	                       magnitude_i16(original[4]) != threshold)) return;
	const uint32_t old_bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    3, 0, left, above, best->coeff, NULL, search->probs);
	const uint32_t old_rate = rate_penalty(search->lambda, old_bits, search->fractional);
	uint32_t lowest = old_rate + sse4x4_boundary_shifted(src, best->pred, best->res, 0);
	EncBpredCandidate winner = *best;
	for (int i = 1; i <= 4; i += 3) {
		if (magnitude_i16(original[i]) != threshold) continue;
		EncBpredCandidate trial = *best;
		trial.coeff[i] = original[i] < 0 ? -1 : 1;
		refine_dc_quant4x4(trial.coeff, search->dc_step, search->ac_step, src, trial.pred, trial.res);
		const uint32_t bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
		    3, 0, left, above, trial.coeff, &trial.has, search->probs);
		const uint32_t rate = rate_penalty(search->lambda, bits, search->fractional);
		const uint32_t score = rate + sse4x4_boundary_shifted(src, trial.pred, trial.res, 0);
		if (score >= lowest) continue;
		trial.distortion = sse4x4_src_vs_recon(src, trial.pred, trial.res);
		if (trial.distortion >= best->distortion) continue;
		trial.cost = best->cost - best->distortion - old_rate + rate + trial.distortion;
		lowest = score;
		winner = trial;
	}
	*best = winner;
}

static int edit_ac(EncBpredCandidate* best, const EncBpredSearch* search, const uint8_t src[16],
                   unsigned left, unsigned above, int tail) {
	int index = 0;
	if (tail) {
		index = enc_vp8_last_ac(best->coeff);
		if (magnitude_i16(best->coeff[index]) != 1) return 0;
	} else {
		for (int i = 1; i < 16; i++) {
			if (magnitude_i16(best->coeff[i]) == 1 && i / 4 + i % 4 > index / 4 + index % 4) index = i;
		}
	}
	if (!index) return 0;
	int16_t trial[16], res[16];
	memcpy(trial, best->coeff, sizeof(trial));
	trial[index] = 0;
	const uint32_t old = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    3, 0, left, above, best->coeff, NULL, search->probs);
	const uint32_t bits = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    3, 0, left, above, trial, NULL, search->probs);
	if (bits >= old) return 0;
	dequant4x4_inplace(trial, search->dc_step, search->ac_step);
	inv_dct4x4(trial, res);
	if (sse4x4_boundary_shifted(src, best->pred, res, 0) >
	    sse4x4_boundary_shifted(src, best->pred, best->res, 0)) return 0;
	const uint32_t before = sse4x4_src_vs_recon(src, best->pred, best->res) +
	    frequency_error(src, best->pred, best->res, 1, search->weight);
	const uint32_t after = sse4x4_src_vs_recon(src, best->pred, res) +
	    frequency_error(src, best->pred, res, 1, search->weight);
	if (after >= before + rate_penalty(search->lambda, old - bits, 1)) return 0;
	best->coeff[index] = 0;
	memcpy(best->res, res, sizeof(res));
	return 1;
}

static void trellis_fixed_prediction(int16_t blocks[][16], int plane, const int16_t* y2_dc,
                                     const uint8_t* src, uint32_t src_stride, uint32_t w, uint32_t h,
                                     uint32_t x0, uint32_t y0, const uint8_t* pred, uint32_t side,
                                     int dc_step, int ac_step, uint32_t lambda,
                                     const uint8_t probs[4][8][3][11], uint8_t* recon, int fast) {
	uint8_t above[4] = {0};
	for (uint32_t by = 0, n = 0; by < side; by += 4) {
		uint8_t left = 0;
		for (uint32_t bx = 0; bx < side; bx += 4, n++) {
			uint8_t src4[16], pred4[16];
			int16_t residual[16];
			fill4x4_clamped(src4, src, src_stride, w, h, x0 + bx, y0 + by);
			for (uint32_t y = 0; y < 4; y++) memcpy(pred4 + 4 * y, pred + (by + y) * side + bx, 4);
			const int changed = try_ac_trellis(blocks[n], src4, pred4, dc_step, ac_step, plane,
			                                  y2_dc ? y2_dc[n] : 0, left, above[bx / 4], lambda,
			                                  probs, NULL, residual, fast);
			if (changed && recon) {
				for (uint32_t y = 0; y < 4; y++) {
					for (uint32_t x = 0; x < 4; x++) {
						const unsigned i = y * 4 + x;
						recon[(by + y) * side + bx + x] = clamp255_i32(pred4[i] + residual[i]);
					}
				}
			}
			left = 0;
			for (int i = plane == 0; i < 16; i++) left |= (uint8_t)(blocks[n][i] != 0);
			above[bx / 4] = left;
		}
	}
}

static uint32_t sad8x8_plane_src_vs_pred(const uint8_t* src,
	                                     uint32_t src_stride,
	                                     uint32_t w,
	                                     uint32_t h,
	                                     uint32_t x0,
	                                     uint32_t y0,
	                                     const uint8_t pred[8 * 8]) {
	uint32_t sad = 0;
	for (uint32_t dy = 0; dy < 8; dy++) {
		for (uint32_t dx = 0; dx < 8; dx++) {
			uint8_t s = load_clamped(src, src_stride, w, h, x0 + dx, y0 + dy);
			uint8_t p = pred[(dy * 8u) + dx];
			int d = (int)s - (int)p;
			sad += (uint32_t)(d < 0 ? -d : d);
		}
	}
	return sad;
}

static void inv_wht4x4(const int16_t* input, int16_t* output) {
	vp8_inv_wht4x4(input, output);
}

static void inv_dct4x4(const int16_t* input, int16_t* output) {
	vp8_inv_dct4x4(input, output);
}

int enc_vp8_recon_alloc(uint32_t width, uint32_t height, EncVp8ReconPlanes* out) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	*out = (EncVp8ReconPlanes){0};

	if (width == 0 || height == 0) {
		errno = EINVAL;
		return -1;
	}
	const uint32_t mb_cols = (width + 15u) >> 4;
	const uint32_t mb_rows = (height + 15u) >> 4;
	if (mb_cols == 0 || mb_rows == 0) {
		errno = EINVAL;
		return -1;
	}
	const uint32_t y_stride = mb_cols * 16u;
	const uint32_t uv_stride = mb_cols * 8u;
	const uint32_t y_h = mb_rows * 16u;
	const uint32_t uv_h = mb_rows * 8u;

	size_t y_bytes = (size_t)y_stride * (size_t)y_h;
	size_t uv_bytes = (size_t)uv_stride * (size_t)uv_h;
	uint8_t* y = (uint8_t*)malloc(y_bytes);
	uint8_t* u = (uint8_t*)malloc(uv_bytes);
	uint8_t* v = (uint8_t*)malloc(uv_bytes);
	if (!y || !u || !v) {
		free(y);
		free(u);
		free(v);
		errno = ENOMEM;
		return -1;
	}
	memset(y, 0x80, y_bytes);
	memset(u, 0x80, uv_bytes);
	memset(v, 0x80, uv_bytes);

	out->width = width;
	out->height = height;
	out->mb_cols = mb_cols;
	out->mb_rows = mb_rows;
	out->y_stride = y_stride;
	out->uv_stride = uv_stride;
	out->y = y;
	out->u = u;
	out->v = v;
	return 0;
}

void enc_vp8_recon_free(EncVp8ReconPlanes* p) {
	if (!p) return;
	free(p->y);
	free(p->u);
	free(p->v);
	*p = (EncVp8ReconPlanes){0};
}

static void dequant4x4_inplace(int16_t coeffs[16], int dc_step, int ac_step) {
	coeffs[0] = (int16_t)((int)coeffs[0] * dc_step);
	for (int i = 1; i < 16; ++i) {
		coeffs[i] = (int16_t)((int)coeffs[i] * ac_step);
	}
}

static void dequant_i16_luma(const int16_t coeffs[16], int16_t y2_dc, int ac_step, int16_t out[16]) {
	out[0] = y2_dc; // Already dequantized before the inverse Walsh transform.
	for (int i = 1; i < 16; i++) out[i] = (int16_t)((int)coeffs[i] * ac_step);
}

int enc_vp8_encode_dc_pred_inloop(const EncYuv420Image* yuv,
                                 int quality,
                                 int16_t** coeffs_out,
                                 size_t* coeffs_count_out,
                                 uint8_t* qindex_out) {
	if (!coeffs_out || !coeffs_count_out || !qindex_out) {
		errno = EINVAL;
		return -1;
	}
	*coeffs_out = NULL;
	*coeffs_count_out = 0;
	*qindex_out = 0;
	if (!yuv || !yuv->y || !yuv->u || !yuv->v || yuv->width == 0 || yuv->height == 0) {
		errno = EINVAL;
		return -1;
	}

	const uint32_t w = yuv->width;
	const uint32_t h = yuv->height;
	const uint32_t mb_cols = (w + 15u) >> 4;
	const uint32_t mb_rows = (h + 15u) >> 4;
	const uint32_t mb_total = mb_cols * mb_rows;
	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	const size_t coeffs_total = (size_t)mb_total * coeffs_per_mb;
	if (mb_total == 0 || coeffs_total > (SIZE_MAX / sizeof(int16_t))) {
		errno = EOVERFLOW;
		return -1;
	}
	int16_t* out = (int16_t*)malloc(coeffs_total * sizeof(int16_t));
	if (!out) {
		errno = ENOMEM;
		return -1;
	}

	EncVp8ReconPlanes recon;
	if (enc_vp8_recon_alloc(w, h, &recon) != 0) {
		free(out);
		return -1;
	}

	const int qindex = enc_vp8_qindex_from_quality_libwebp(quality);
	EncVp8QuantFactors qf;
	enc_vp8_quant_factors_from_qindex(qindex, 0, 0, 0, 0, 0, &qf);
	*qindex_out = (uint8_t)qf.qindex;

	const uint32_t uv_w = (w + 1u) >> 1;
	const uint32_t uv_h = (h + 1u) >> 1;

	uint8_t src4[16];
	uint8_t ref4[16];
	int16_t tmp[16][16];
	int16_t y2[16];
	int16_t y2_deq[16];
	int16_t y_dc16[16];

	for (uint32_t mby = 0; mby < mb_rows; ++mby) {
		for (uint32_t mbx = 0; mbx < mb_cols; ++mbx) {
			const uint32_t x0 = mbx * 16u;
			const uint32_t y0 = mby * 16u;
			const uint32_t ux0 = mbx * 8u;
			const uint32_t uy0 = mby * 8u;

			// Predictor DC for Y from reconstructed neighbors.
			uint8_t top16[16];
			uint8_t left16[16];
			const uint8_t* top_ptr = NULL;
			const uint8_t* left_ptr = NULL;
			if (mby > 0) {
				for (uint32_t i = 0; i < 16; i++) {
					top16[i] = recon.y[(size_t)(y0 - 1) * recon.y_stride + (size_t)(x0 + i)];
				}
				top_ptr = top16;
			}
			if (mbx > 0) {
				for (uint32_t i = 0; i < 16; i++) {
					left16[i] = recon.y[(size_t)(y0 + i) * recon.y_stride + (size_t)(x0 - 1)];
				}
				left_ptr = left16;
			}
			const uint8_t dc_y = dc_value(left_ptr, top_ptr, 16, 16, 5);

			// Predictor DC for U/V from reconstructed neighbors.
			uint8_t top8_u[8], left8_u[8], top8_v[8], left8_v[8];
			const uint8_t* top_u = NULL;
			const uint8_t* left_u = NULL;
			const uint8_t* top_v = NULL;
			const uint8_t* left_v = NULL;
			if (mby > 0) {
				for (uint32_t i = 0; i < 8; i++) {
					top8_u[i] = recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)];
					top8_v[i] = recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)];
				}
				top_u = top8_u;
				top_v = top8_v;
			}
			if (mbx > 0) {
				for (uint32_t i = 0; i < 8; i++) {
					left8_u[i] = recon.u[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)];
					left8_v[i] = recon.v[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)];
				}
				left_u = left8_u;
				left_v = left8_v;
			}
			const uint8_t dc_u = dc_value(left_u, top_u, 8, 8, 4);
			const uint8_t dc_v = dc_value(left_v, top_v, 8, 8, 4);

			// Y forward transform, extract DCs into Y2.
			fill4x4_const(ref4, dc_y);
			for (uint32_t n = 0; n < 16; ++n) {
				const uint32_t bx = (n & 3u) * 4u;
				const uint32_t by = (n >> 2) * 4u;
				fill4x4_clamped(src4, yuv->y, yuv->y_stride, w, h, x0 + bx, y0 + by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, tmp[n]);
			}
			enc_vp8_ftransform_wht(&tmp[0][0], y2);
			for (int n = 0; n < 16; ++n) tmp[n][0] = 0;

			// Quantize Y2 and Y blocks.
			{
				int16_t y2q[16];
				for (int i = 0; i < 16; ++i) y2q[i] = y2[i];
				enc_vp8_quantize4x4_inplace(y2q, qf.y2_dc, qf.y2_ac);
				for (int i = 0; i < 16; ++i) y2[i] = y2q[i];
			}
			for (int n = 0; n < 16; ++n) {
				enc_vp8_quantize4x4_inplace(tmp[n], qf.y1_dc, qf.y1_ac);
			}

			// U/V forward transforms + quant.
			int16_t ublk[4][16];
			int16_t vblk[4][16];
			fill4x4_const(ref4, dc_u);
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->u, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, ublk[n]);
				enc_vp8_quantize4x4_inplace(ublk[n], qf.uv_dc, qf.uv_ac);
			}
			fill4x4_const(ref4, dc_v);
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->v, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, vblk[n]);
				enc_vp8_quantize4x4_inplace(vblk[n], qf.uv_dc, qf.uv_ac);
			}

			// Store coeffs for this macroblock.
			const size_t mb_index = (size_t)mby * (size_t)mb_cols + (size_t)mbx;
			int16_t* dst = out + mb_index * coeffs_per_mb;
			for (int i = 0; i < 16; ++i) dst[i] = y2[i];
			dst += 16;
			for (int n = 0; n < 16; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = tmp[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = ublk[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = vblk[n][i];
				dst += 16;
			}

			// Reconstruct Y.
			for (int i = 0; i < 16; ++i) y2_deq[i] = y2[i];
			dequant4x4_inplace(y2_deq, qf.y2_dc, qf.y2_ac);
			inv_wht4x4(y2_deq, y_dc16);
			for (int n = 0; n < 16; ++n) {
				int16_t block_coeffs[16];
				dequant_i16_luma(tmp[n], y_dc16[n], qf.y1_ac, block_coeffs);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 3) * 4u;
				const uint32_t by = (uint32_t)(n >> 2) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.y + (size_t)(y0 + by + dy) * recon.y_stride + (size_t)(x0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						int32_t v = (int32_t)dc_y + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}

			// Reconstruct U.
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = ublk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.u + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						int32_t v = (int32_t)dc_u + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}

			// Reconstruct V.
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = vblk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.v + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						int32_t v = (int32_t)dc_v + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}
		}
	}

	enc_vp8_recon_free(&recon);
	*coeffs_out = out;
	*coeffs_count_out = coeffs_total;
	return 0;
}

typedef struct {
	const uint8_t* y_modes;
	const uint8_t* b_modes;
} EncRdoModeHints;

static int enc_vp8_encode_bpred_uv_rdo_inloop_pass(const EncYuv420Image* yuv,
								  int quality,
								  const uint8_t coeff_probs_override[4][8][3][11],
								  uint8_t** y_modes_out,
								  size_t* y_modes_count_out,
								  uint8_t** b_modes_out,
								  size_t* b_modes_count_out,
								  uint8_t** uv_modes_out,
								  size_t* uv_modes_count_out,
								  int16_t** coeffs_out,
								  size_t* coeffs_count_out,
								  uint8_t* qindex_out,
								  const EncVp8Segmentation* segmentation,
								  EncVp8LoopFilterParams* auto_filter_out,
								  const EncRdoModeHints* hints,
								  const EncBpredRdoTuning* tuning);

int enc_vp8_encode_bpred_uv_rdo_inloop(const EncYuv420Image* yuv,
					 int quality,
					 EncVp8TokenProbsMode token_probs_mode,
					 uint8_t** y_modes_out,
					 size_t* y_modes_count_out,
					 uint8_t** b_modes_out,
					 size_t* b_modes_count_out,
					 uint8_t** uv_modes_out,
					 size_t* uv_modes_count_out,
					 int16_t** coeffs_out,
					 size_t* coeffs_count_out,
					 uint8_t* qindex_out,
					 const EncVp8Segmentation* segmentation,
					 EncVp8LoopFilterParams* auto_filter_out,
					 const EncBpredRdoTuning* tuning) {
	if (tuning &&
	    ((tuning->lookahead_width && tuning->lookahead_width != 2 && tuning->lookahead_width != 4) ||
	     tuning->shortlist_gap_pct > 200 ||
	     (tuning->trace_modes && !vp8_token_partition_count_valid(tuning->trace_partitions)) ||
	     (tuning->trace_modes && (tuning->shortlist_gap_pct || tuning->satd_prune_k || tuning->reuse_modes)))) {
		errno = EINVAL;
		return -1;
	}
	const int refine = tuning && !tuning->single_pass && tuning->rate_mode != 0 &&
	                   token_probs_mode != ENC_VP8_TOKEN_PROBS_DEFAULT;
	EncProfile* profile = tuning ? tuning->profile : NULL;

	// Pass 1: always run with default probability tables for entropy-rate estimation.
	uint8_t* y1 = NULL;
	size_t y1n = 0;
	uint8_t* b1 = NULL;
	size_t b1n = 0;
	uint8_t* uv1 = NULL;
	size_t uv1n = 0;
	int16_t* c1 = NULL;
	size_t c1n = 0;
	uint8_t q1 = 0;

	if (profile && refine && yuv && yuv->width <= 16383 && yuv->height <= 16383) {
		const size_t total = ((yuv->width + 15) >> 4) * ((yuv->height + 15) >> 4);
		profile->sampled_edges = malloc(((total + 127) / 128) * 32);
		if (!profile->sampled_edges) {
			errno = ENOMEM;
			return -1;
		}
	}
	const uint64_t pass1_start = enc_profile_start(profile != NULL);
	EncBpredRdoTuning first;
	if (refine && tuning->fast_first) {
		first = *tuning;
		first.rate_mode = 0;
		first.satd_prune_k = 2;
	}
	int rc = enc_vp8_encode_bpred_uv_rdo_inloop_pass(yuv,
	                                               quality,
	                                               /*coeff_probs_override=*/NULL,
	                                               &y1,
	                                               &y1n,
	                                               &b1,
	                                               &b1n,
	                                               &uv1,
	                                               &uv1n,
	                                               &c1,
	                                               &c1n,
	                                               &q1,
	                                               segmentation,
	                                               refine ? NULL : auto_filter_out,
	                                               NULL,
	                                               refine && tuning->fast_first ? &first : tuning);
	ENC_PROFILE_ADD(profile, pass1_ns, pass1_start);
	if (rc != 0) {
		if (profile) {
			free(profile->sampled_edges);
			profile->sampled_edges = NULL;
		}
		return rc;
	}

	// Only refine when a rate estimator is enabled AND token probs are adaptive.
	if (!refine) {
		*y_modes_out = y1;
		*y_modes_count_out = y1n;
		*b_modes_out = b1;
		*b_modes_count_out = b1n;
		*uv_modes_out = uv1;
		*uv_modes_count_out = uv1n;
		*coeffs_out = c1;
		*coeffs_count_out = c1n;
		*qindex_out = q1;
		return 0;
	}

	// Pass 2: derive a coeff-prob table from pass1, and use it for rate estimation.
	const uint64_t probs_start = enc_profile_start(profile != NULL);
	const uint32_t mb_cols = (yuv->width + 15u) >> 4;
	const uint32_t mb_rows = (yuv->height + 15u) >> 4;
	uint8_t probs1[4][8][3][11];
	if (token_probs_mode == ENC_VP8_TOKEN_PROBS_ADAPTIVE2) {
		enc_vp8_compute_adaptive_coeff_probs2(probs1, mb_cols, mb_rows, y1, c1);
	} else {
		enc_vp8_compute_adaptive_coeff_probs(probs1, mb_cols, mb_rows, y1, c1);
	}
	ENC_PROFILE_ADD(profile, rdo_probs_ns, probs_start);
	if (profile) memcpy(profile->first_probs, probs1, sizeof(probs1));

	if (!profile) {
		free(c1);
		free(uv1);
	}
	const int reuse = tuning && tuning->reuse_modes;
	if (!reuse && !profile) {
		free(b1);
		free(y1);
		b1 = y1 = NULL;
	}
	const EncRdoModeHints hints = {y1, b1};
	const uint64_t pass2_start = enc_profile_start(profile != NULL);
	rc = enc_vp8_encode_bpred_uv_rdo_inloop_pass(yuv,
	                                             quality,
	                                             (const uint8_t (*)[8][3][11])probs1,
	                                             y_modes_out,
	                                             y_modes_count_out,
	                                             b_modes_out,
	                                             b_modes_count_out,
	                                             uv_modes_out,
	                                             uv_modes_count_out,
	                                             coeffs_out,
	                                             coeffs_count_out,
	                                             qindex_out,
	                                             segmentation,
	                                             auto_filter_out,
	                                             reuse ? &hints : NULL,
	                                             tuning);
	ENC_PROFILE_ADD(profile, pass2_ns, pass2_start);
	if (profile) {
		free(profile->sampled_edges);
		profile->sampled_edges = NULL;
		if (rc == 0) {
			profile->pass_mbs = y1n;
			for (size_t i = 0; i < y1n; i++) {
				profile->changed_y += y1[i] != (*y_modes_out)[i];
				profile->changed_uv += uv1[i] != (*uv_modes_out)[i];
				if (y1[i] == 4 && (*y_modes_out)[i] == 4)
					for (size_t j = 16 * i; j < 16 * i + 16; j++)
						profile->changed_b += b1[j] != (*b_modes_out)[j];
			}
			for (size_t i = 0; i < c1n; i++) profile->changed_coeffs += c1[i] != (*coeffs_out)[i];
		}
		free(c1);
		free(uv1);
	}
	free(b1);
	free(y1);
	return rc;
}


int enc_vp8_encode_i16x16_uv_sad_inloop(const EncYuv420Image* yuv,
	                                    int quality,
	                                    uint8_t** y_modes_out,
	                                    size_t* y_modes_count_out,
	                                    uint8_t** uv_modes_out,
	                                    size_t* uv_modes_count_out,
	                                    int16_t** coeffs_out,
	                                    size_t* coeffs_count_out,
	                                    uint8_t* qindex_out) {
	if (!y_modes_out || !y_modes_count_out || !uv_modes_out || !uv_modes_count_out || !coeffs_out || !coeffs_count_out ||
	    !qindex_out) {
		errno = EINVAL;
		return -1;
	}
	*y_modes_out = NULL;
	*y_modes_count_out = 0;
	*uv_modes_out = NULL;
	*uv_modes_count_out = 0;
	*coeffs_out = NULL;
	*coeffs_count_out = 0;
	*qindex_out = 0;
	if (!yuv || !yuv->y || !yuv->u || !yuv->v || yuv->width == 0 || yuv->height == 0) {
		errno = EINVAL;
		return -1;
	}

	const uint32_t w = yuv->width;
	const uint32_t h = yuv->height;
	const uint32_t mb_cols = (w + 15u) >> 4;
	const uint32_t mb_rows = (h + 15u) >> 4;
	const uint32_t mb_total = mb_cols * mb_rows;
	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	const size_t coeffs_total = (size_t)mb_total * coeffs_per_mb;
	if (mb_total == 0 || coeffs_total > (SIZE_MAX / sizeof(int16_t))) {
		errno = EOVERFLOW;
		return -1;
	}

	uint8_t* y_modes = (uint8_t*)malloc((size_t)mb_total);
	uint8_t* uv_modes = (uint8_t*)malloc((size_t)mb_total);
	if (!y_modes || !uv_modes) {
		free(y_modes);
		free(uv_modes);
		errno = ENOMEM;
		return -1;
	}

	int16_t* out = (int16_t*)malloc(coeffs_total * sizeof(int16_t));
	if (!out) {
		free(y_modes);
		free(uv_modes);
		errno = ENOMEM;
		return -1;
	}

	EncVp8ReconPlanes recon;
	if (enc_vp8_recon_alloc(w, h, &recon) != 0) {
		free(out);
		free(y_modes);
		free(uv_modes);
		return -1;
	}

	const int qindex = enc_vp8_qindex_from_quality_libwebp(quality);
	EncVp8QuantFactors qf;
	enc_vp8_quant_factors_from_qindex(qindex, 0, 0, 0, 0, 0, &qf);
	*qindex_out = (uint8_t)qf.qindex;

	const uint32_t uv_w = (w + 1u) >> 1;
	const uint32_t uv_h = (h + 1u) >> 1;

	uint8_t src4[16];
	uint8_t ref4[16];
	int16_t tmp[16][16];
	int16_t y2[16];
	int16_t y2_deq[16];
	int16_t y_dc16[16];

	uint8_t pred_y16[16 * 16];
	uint8_t pred_tmp[16 * 16];
	uint8_t pred_u8[8 * 8];
	uint8_t pred_v8[8 * 8];
	uint8_t pred_u_tmp[8 * 8];
	uint8_t pred_v_tmp[8 * 8];

	for (uint32_t mby = 0; mby < mb_rows; ++mby) {
		for (uint32_t mbx = 0; mbx < mb_cols; ++mbx) {
			const uint32_t x0 = mbx * 16u;
			const uint32_t y0 = mby * 16u;
			const uint32_t ux0 = mbx * 8u;
			const uint32_t uy0 = mby * 8u;

			// Build A/L neighbor vectors from reconstructed luma.
			uint8_t A16[16];
			uint8_t L16[16];
			int have_above = (mby > 0);
			int have_left = (mbx > 0);
			for (uint32_t i = 0; i < 16; i++) {
				A16[i] = have_above ? recon.y[(size_t)(y0 - 1) * recon.y_stride + (size_t)(x0 + i)] : 127;
				L16[i] = have_left ? recon.y[(size_t)(y0 + i) * recon.y_stride + (size_t)(x0 - 1)] : 129;
			}
			uint8_t above_left = 127;
			if (have_above && have_left) {
				above_left = recon.y[(size_t)(y0 - 1) * recon.y_stride + (size_t)(x0 - 1)];
			} else {
				above_left = have_above ? 129 : 127;
			}

			// Choose I16 mode by SSE (distortion).
			uint32_t best_sse = 0xFFFFFFFFu;
			Vp8I16Mode best_mode = VP8_I16_DC_PRED;
			for (Vp8I16Mode mode = VP8_I16_DC_PRED; mode <= VP8_I16_TM_PRED; mode++) {
				pred16x16_build(pred_tmp, mode, A16, L16, have_above, have_left, 127, 129, above_left);
				uint32_t sse = sse16x16_src_vs_pred(yuv, w, h, x0, y0, pred_tmp);
				if (sse < best_sse) {
					best_sse = sse;
					best_mode = mode;
				}
			}
			pred16x16_build(pred_y16, best_mode, A16, L16, have_above, have_left, 127, 129, above_left);
			const size_t mb_index = (size_t)mby * (size_t)mb_cols + (size_t)mbx;
			y_modes[mb_index] = (uint8_t)best_mode;

			// Choose UV (8x8) mode by SSE against U+V.
			int have_above_c = (mby > 0);
			int have_left_c = (mbx > 0);
			uint8_t A8u[8];
			uint8_t L8u[8];
			uint8_t A8v[8];
			uint8_t L8v[8];
			for (uint32_t i = 0; i < 8; i++) {
				A8u[i] = have_above_c ? recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				A8v[i] = have_above_c ? recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				L8u[i] = have_left_c ? recon.u[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
				L8v[i] = have_left_c ? recon.v[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
			}
			uint8_t above_left_u = 127;
			uint8_t above_left_v = 127;
			if (have_above_c && have_left_c) {
				above_left_u = recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
				above_left_v = recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
			} else {
				uint8_t al = have_above_c ? 129 : 127;
				above_left_u = al;
				above_left_v = al;
			}

			uint32_t best_uv_sse = 0xFFFFFFFFu;
			Vp8I16Mode best_uv_mode = VP8_I16_DC_PRED;
			for (Vp8I16Mode mode = VP8_I16_DC_PRED; mode <= VP8_I16_TM_PRED; mode++) {
				pred8x8_build(pred_u_tmp, mode, A8u, L8u, have_above_c, have_left_c, 127, 129, above_left_u);
				pred8x8_build(pred_v_tmp, mode, A8v, L8v, have_above_c, have_left_c, 127, 129, above_left_v);
				uint32_t sse_u = sse8x8_plane_src_vs_pred(yuv->u, yuv->uv_stride, uv_w, uv_h, ux0, uy0, pred_u_tmp);
				uint32_t sse_v = sse8x8_plane_src_vs_pred(yuv->v, yuv->uv_stride, uv_w, uv_h, ux0, uy0, pred_v_tmp);
				uint32_t sse = sse_u + sse_v;
				if (sse < best_uv_sse) {
					best_uv_sse = sse;
					best_uv_mode = mode;
				}
			}
			pred8x8_build(pred_u8, best_uv_mode, A8u, L8u, have_above_c, have_left_c, 127, 129, above_left_u);
			pred8x8_build(pred_v8, best_uv_mode, A8v, L8v, have_above_c, have_left_c, 127, 129, above_left_v);
			uv_modes[mb_index] = (uint8_t)best_uv_mode;

			// Y forward transform (mode-aware predictor), extract DCs into Y2.
			for (uint32_t n = 0; n < 16; ++n) {
				const uint32_t bx = (n & 3u) * 4u;
				const uint32_t by = (n >> 2) * 4u;
				fill4x4_clamped(src4, yuv->y, yuv->y_stride, w, h, x0 + bx, y0 + by);
				pred16_fill4x4(ref4, pred_y16, bx, by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, tmp[n]);
			}
			enc_vp8_ftransform_wht(&tmp[0][0], y2);
			for (int n = 0; n < 16; ++n) tmp[n][0] = 0;

			// Quantize Y2 and Y blocks.
			{
				int16_t y2q[16];
				for (int i = 0; i < 16; ++i) y2q[i] = y2[i];
				enc_vp8_quantize4x4_inplace(y2q, qf.y2_dc, qf.y2_ac);
				for (int i = 0; i < 16; ++i) y2[i] = y2q[i];
			}
			for (int n = 0; n < 16; ++n) {
				enc_vp8_quantize4x4_inplace(tmp[n], qf.y1_dc, qf.y1_ac);
			}

			// U/V forward transforms + quant (mode-aware predictors).
			int16_t ublk[4][16];
			int16_t vblk[4][16];
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->u, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				pred8_fill4x4(ref4, pred_u8, bx, by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, ublk[n]);
				enc_vp8_quantize4x4_inplace(ublk[n], qf.uv_dc, qf.uv_ac);
			}
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->v, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				pred8_fill4x4(ref4, pred_v8, bx, by);
				enc_vp8_ftransform4x4(src4, 4, ref4, 4, vblk[n]);
				enc_vp8_quantize4x4_inplace(vblk[n], qf.uv_dc, qf.uv_ac);
			}

			// Store coeffs for this macroblock.
			int16_t* dst = out + mb_index * coeffs_per_mb;
			for (int i = 0; i < 16; ++i) dst[i] = y2[i];
			dst += 16;
			for (int n = 0; n < 16; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = tmp[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = ublk[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = vblk[n][i];
				dst += 16;
			}

			// Reconstruct Y (mode-aware predictor).
			for (int i = 0; i < 16; ++i) y2_deq[i] = y2[i];
			dequant4x4_inplace(y2_deq, qf.y2_dc, qf.y2_ac);
			inv_wht4x4(y2_deq, y_dc16);
			for (int n = 0; n < 16; ++n) {
				int16_t block_coeffs[16];
				dequant_i16_luma(tmp[n], y_dc16[n], qf.y1_ac, block_coeffs);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 3) * 4u;
				const uint32_t by = (uint32_t)(n >> 2) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.y + (size_t)(y0 + by + dy) * recon.y_stride + (size_t)(x0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						uint8_t p = pred_y16[(by + dy) * 16u + (bx + dx)];
						int32_t v = (int32_t)p + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}

			// Reconstruct U.
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = ublk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.u + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						uint8_t p = pred_u8[(by + dy) * 8u + (bx + dx)];
						int32_t v = (int32_t)p + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}

			// Reconstruct V.
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = vblk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.v + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						uint8_t p = pred_v8[(by + dy) * 8u + (bx + dx)];
						int32_t v = (int32_t)p + (int32_t)res[dy * 4 + dx];
						row[dx] = clamp255_i32(v);
					}
				}
			}
		}
	}

	enc_vp8_recon_free(&recon);
	*y_modes_out = y_modes;
	*y_modes_count_out = (size_t)mb_total;
	*uv_modes_out = uv_modes;
	*uv_modes_count_out = (size_t)mb_total;
	*coeffs_out = out;
	*coeffs_count_out = coeffs_total;
	return 0;
}

int enc_vp8_encode_i16x16_sad_inloop(const EncYuv420Image* yuv,
	                                int quality,
	                                uint8_t** y_modes_out,
	                                size_t* y_modes_count_out,
	                                int16_t** coeffs_out,
	                                size_t* coeffs_count_out,
	                                uint8_t* qindex_out) {
	uint8_t* uv_modes = NULL;
	size_t uv_modes_count = 0;
	int rc = enc_vp8_encode_i16x16_uv_sad_inloop(yuv,
	                                           quality,
	                                           y_modes_out,
	                                           y_modes_count_out,
	                                           &uv_modes,
	                                           &uv_modes_count,
	                                           coeffs_out,
	                                           coeffs_count_out,
	                                           qindex_out);
	free(uv_modes);
	return rc;
}

int enc_vp8_encode_bpred_uv_sad_inloop(const EncYuv420Image* yuv,
								 int quality,
								 uint8_t** y_modes_out,
								 size_t* y_modes_count_out,
								 uint8_t** b_modes_out,
								 size_t* b_modes_count_out,
								 uint8_t** uv_modes_out,
								 size_t* uv_modes_count_out,
								 int16_t** coeffs_out,
								 size_t* coeffs_count_out,
								 uint8_t* qindex_out) {
	if (!y_modes_out || !y_modes_count_out || !b_modes_out || !b_modes_count_out || !uv_modes_out || !uv_modes_count_out ||
	    !coeffs_out || !coeffs_count_out || !qindex_out) {
		errno = EINVAL;
		return -1;
	}
	*y_modes_out = NULL;
	*y_modes_count_out = 0;
	*b_modes_out = NULL;
	*b_modes_count_out = 0;
	*uv_modes_out = NULL;
	*uv_modes_count_out = 0;
	*coeffs_out = NULL;
	*coeffs_count_out = 0;
	*qindex_out = 0;
	if (!yuv || !yuv->y || !yuv->u || !yuv->v || yuv->width == 0 || yuv->height == 0) {
		errno = EINVAL;
		return -1;
	}

	const uint32_t w = yuv->width;
	const uint32_t h = yuv->height;
	const uint32_t mb_cols = (w + 15u) >> 4;
	const uint32_t mb_rows = (h + 15u) >> 4;
	const uint32_t mb_total = mb_cols * mb_rows;
	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	const size_t coeffs_total = (size_t)mb_total * coeffs_per_mb;
	if (mb_total == 0 || coeffs_total > (SIZE_MAX / sizeof(int16_t))) {
		errno = EOVERFLOW;
		return -1;
	}

	uint8_t* y_modes = (uint8_t*)malloc((size_t)mb_total);
	uint8_t* uv_modes = (uint8_t*)malloc((size_t)mb_total);
	uint8_t* b_modes = (uint8_t*)malloc((size_t)mb_total * 16u);
	if (!y_modes || !uv_modes || !b_modes) {
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		errno = ENOMEM;
		return -1;
	}

	int16_t* out = (int16_t*)malloc(coeffs_total * sizeof(int16_t));
	if (!out) {
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		errno = ENOMEM;
		return -1;
	}
	memset(out, 0, coeffs_total * sizeof(int16_t));

	EncVp8ReconPlanes recon;
	if (enc_vp8_recon_alloc(w, h, &recon) != 0) {
		free(out);
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		return -1;
	}

	const int qindex = enc_vp8_qindex_from_quality_libwebp(quality);
	EncVp8QuantFactors qf;
	enc_vp8_quant_factors_from_qindex(qindex, 0, 0, 0, 0, 0, &qf);
	*qindex_out = (uint8_t)qf.qindex;

	const uint32_t uv_w = (w + 1u) >> 1;
	const uint32_t uv_h = (h + 1u) >> 1;

	uint32_t ymode_min_bits_q8 = 0xFFFFFFFFu;
	for (int m = 0; m <= 4; m++) {
		const uint32_t bits_q8 = enc_vp8_estimate_keyframe_ymode_bits_q8(m);
		if (bits_q8 < ymode_min_bits_q8) ymode_min_bits_q8 = bits_q8;
	}
	uint32_t uv_mode_min_bits_q8 = 0xFFFFFFFFu;
	for (int m = 0; m <= 3; m++) {
		const uint32_t bits_q8 = enc_vp8_estimate_keyframe_uv_mode_bits_q8(m);
		if (bits_q8 < uv_mode_min_bits_q8) uv_mode_min_bits_q8 = bits_q8;
	}
	uint8_t src4[16];
	uint8_t pred4[16];
	uint8_t pred_u8[8 * 8];
	uint8_t pred_v8[8 * 8];
	uint8_t pred_u_tmp[8 * 8];
	uint8_t pred_v_tmp[8 * 8];

	for (uint32_t mby = 0; mby < mb_rows; ++mby) {
		for (uint32_t mbx = 0; mbx < mb_cols; ++mbx) {
			const uint32_t x0 = mbx * 16u;
			const uint32_t y0 = mby * 16u;
			const uint32_t ux0 = mbx * 8u;
			const uint32_t uy0 = mby * 8u;
			const size_t mb_index = (size_t)mby * (size_t)mb_cols + (size_t)mbx;
			y_modes[mb_index] = 4; // default to B_PRED; may be overridden by I16 below

			// Choose UV (8x8) mode by SAD against U+V (uses reconstructed chroma neighbors).
			int have_above_c = (mby > 0);
			int have_left_c = (mbx > 0);
			uint8_t A8u[8];
			uint8_t L8u[8];
			uint8_t A8v[8];
			uint8_t L8v[8];
			for (uint32_t i = 0; i < 8; i++) {
				A8u[i] = have_above_c ? recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				A8v[i] = have_above_c ? recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				L8u[i] = have_left_c ? recon.u[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
				L8v[i] = have_left_c ? recon.v[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
			}
			uint8_t above_left_u = 127;
			uint8_t above_left_v = 127;
			if (have_above_c && have_left_c) {
				above_left_u = recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
				above_left_v = recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
			} else {
				uint8_t al = have_above_c ? 129 : 127;
				above_left_u = al;
				above_left_v = al;
			}
			uint32_t best_uv_sad = 0xFFFFFFFFu;
			Vp8I16Mode best_uv_mode = VP8_I16_DC_PRED;
			for (Vp8I16Mode mode = VP8_I16_DC_PRED; mode <= VP8_I16_TM_PRED; mode++) {
				pred8x8_build(pred_u_tmp, mode, A8u, L8u, have_above_c, have_left_c, 127, 129, above_left_u);
				pred8x8_build(pred_v_tmp, mode, A8v, L8v, have_above_c, have_left_c, 127, 129, above_left_v);
				uint32_t sad_u = sad8x8_plane_src_vs_pred(yuv->u, yuv->uv_stride, uv_w, uv_h, ux0, uy0, pred_u_tmp);
				uint32_t sad_v = sad8x8_plane_src_vs_pred(yuv->v, yuv->uv_stride, uv_w, uv_h, ux0, uy0, pred_v_tmp);
				uint32_t sad = sad_u + sad_v;
				if (sad < best_uv_sad) {
					best_uv_sad = sad;
					best_uv_mode = mode;
				}
			}
			pred8x8_build(pred_u8, best_uv_mode, A8u, L8u, have_above_c, have_left_c, 127, 129, above_left_u);
			pred8x8_build(pred_v8, best_uv_mode, A8v, L8v, have_above_c, have_left_c, 127, 129, above_left_v);
			uv_modes[mb_index] = (uint8_t)best_uv_mode;

			// Luma: per subblock choose B mode by SAD; forward transform/quant; reconstruct in scan order.
			for (uint32_t sb_r = 0; sb_r < 4; sb_r++) {
				for (uint32_t sb_c = 0; sb_c < 4; sb_c++) {
					const uint32_t sx = x0 + sb_c * 4u;
					const uint32_t sy = y0 + sb_r * 4u;

					uint8_t A8[9];
					uint8_t L4[4];
					// Top-left (P)
					if (sy == 0) A8[0] = 127;
					else if (sx == 0) A8[0] = 129;
					else A8[0] = recon.y[(size_t)(sy - 1) * recon.y_stride + (size_t)(sx - 1)];

					// Above row A[0..7] in A8[1..8].
					for (uint32_t i = 0; i < 8; i++) {
						if (sy == 0) {
							A8[1 + i] = 127;
							continue;
						}
						uint32_t row = sy - 1;
						uint32_t col;
						if (sb_c == 3 && i >= 4) {
							// RFC 6386 11.4: right-edge special case.
							if (y0 == 0) {
								A8[1 + i] = 127;
								continue;
							}
							row = y0 - 1;
							col = x0 + 16u + (i - 4u);
						} else {
							col = sx + i;
						}
						// recon is padded to macroblock size; still clamp for safety.
						uint32_t max_row = recon.mb_rows * 16u;
						uint32_t max_col = recon.mb_cols * 16u;
						if (max_row) {
							if (row >= max_row) row = max_row - 1u;
						}
						if (max_col) {
							if (col >= max_col) col = max_col - 1u;
						}
						A8[1 + i] = recon.y[(size_t)row * recon.y_stride + (size_t)col];
					}

					// Left column.
					if (sx == 0) {
						for (uint32_t i = 0; i < 4; i++) L4[i] = 129;
					} else {
						for (uint32_t i = 0; i < 4; i++) {
							uint32_t row = sy + i;
							uint32_t max_row = recon.mb_rows * 16u;
							if (max_row && row >= max_row) row = max_row - 1u;
							L4[i] = recon.y[(size_t)row * recon.y_stride + (size_t)(sx - 1)];
						}
					}

					fill4x4_clamped(src4, yuv->y, yuv->y_stride, w, h, sx, sy);

					uint32_t best_sad = 0xFFFFFFFFu;
					Vp8BMode best_mode = B_DC_PRED;
					fill4x4_clamped(src4, yuv->y, yuv->y_stride, w, h, sx, sy);
					for (Vp8BMode mode = B_DC_PRED; mode <= B_HU_PRED; mode++) {
						bpred4x4(pred4, &A8[1], L4, mode);
						uint32_t sad = sad4x4_u8(src4, pred4);
						if (sad < best_sad) {
							best_sad = sad;
							best_mode = mode;
						}
					}
					b_modes[mb_index * 16u + (size_t)(sb_r * 4u + sb_c)] = (uint8_t)best_mode;
					bpred4x4(pred4, &A8[1], L4, best_mode);
					int16_t coeff[16];
					enc_vp8_ftransform4x4(src4, 4, pred4, 4, coeff);
					enc_vp8_quantize4x4_inplace(coeff, qf.y1_dc, qf.y1_ac);

					// Store coeffs: Y2 is not coded; keep it 0. Y blocks start at +16.
					int16_t* mbdst = out + mb_index * coeffs_per_mb;
					int16_t* ydst = mbdst + 16;
					const size_t blk = (size_t)(sb_r * 4u + sb_c);
					for (int i = 0; i < 16; i++) ydst[blk * 16u + (size_t)i] = coeff[i];

					// Reconstruct into recon.y
					int16_t deq[16];
					for (int i = 0; i < 16; i++) deq[i] = coeff[i];
					dequant4x4_inplace(deq, qf.y1_dc, qf.y1_ac);
					int16_t res[16];
					inv_dct4x4(deq, res);
					for (uint32_t dy = 0; dy < 4; dy++) {
						uint8_t* row = recon.y + (size_t)(sy + dy) * recon.y_stride + (size_t)sx;
						for (uint32_t dx = 0; dx < 4; dx++) {
							int32_t v = (int32_t)pred4[dy * 4u + dx] + (int32_t)res[(int)(dy * 4u + dx)];
							row[dx] = clamp255_i32(v);
						}
					}
				}
			}

			// U/V forward transforms + quant (mode-aware predictors).
			int16_t ublk[4][16];
			int16_t vblk[4][16];
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->u, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				pred8_fill4x4(pred4, pred_u8, bx, by);
				enc_vp8_ftransform4x4(src4, 4, pred4, 4, ublk[n]);
				enc_vp8_quantize4x4_inplace(ublk[n], qf.uv_dc, qf.uv_ac);
			}
			for (uint32_t n = 0; n < 4; ++n) {
				const uint32_t bx = (n & 1u) * 4u;
				const uint32_t by = (n >> 1) * 4u;
				fill4x4_clamped(src4, yuv->v, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
				pred8_fill4x4(pred4, pred_v8, bx, by);
				enc_vp8_ftransform4x4(src4, 4, pred4, 4, vblk[n]);
				enc_vp8_quantize4x4_inplace(vblk[n], qf.uv_dc, qf.uv_ac);
			}

			// Store U/V coeffs after Y.
			int16_t* dst = out + mb_index * coeffs_per_mb + 16 + (16 * 16);
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = ublk[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = vblk[n][i];
				dst += 16;
			}

			// Reconstruct U/V.
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = ublk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.u + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						uint8_t p = pred_u8[(by + dy) * 8u + (bx + dx)];
						int32_t v = (int32_t)p + (int32_t)res[(int)(dy * 4u + dx)];
						row[dx] = clamp255_i32(v);
					}
				}
			}
			for (int n = 0; n < 4; ++n) {
				int16_t block_coeffs[16];
				for (int i = 0; i < 16; ++i) block_coeffs[i] = vblk[n][i];
				dequant4x4_inplace(block_coeffs, qf.uv_dc, qf.uv_ac);
				int16_t res[16];
				inv_dct4x4(block_coeffs, res);
				const uint32_t bx = (uint32_t)(n & 1) * 4u;
				const uint32_t by = (uint32_t)(n >> 1) * 4u;
				for (uint32_t dy = 0; dy < 4; ++dy) {
					uint8_t* row = recon.v + (size_t)(uy0 + by + dy) * recon.uv_stride + (size_t)(ux0 + bx);
					for (uint32_t dx = 0; dx < 4; ++dx) {
						uint8_t p = pred_v8[(by + dy) * 8u + (bx + dx)];
						int32_t v = (int32_t)p + (int32_t)res[(int)(dy * 4u + dx)];
						row[dx] = clamp255_i32(v);
					}
				}
			}
		}
	}

	enc_vp8_recon_free(&recon);
	*y_modes_out = y_modes;
	*y_modes_count_out = (size_t)mb_total;
	*b_modes_out = b_modes;
	*b_modes_count_out = (size_t)mb_total * 16u;
	*uv_modes_out = uv_modes;
	*uv_modes_count_out = (size_t)mb_total;
	*coeffs_out = out;
	*coeffs_count_out = coeffs_total;
	return 0;
}


static int enc_vp8_encode_bpred_uv_rdo_inloop_pass(const EncYuv420Image* yuv,
								  int quality,
								  const uint8_t coeff_probs_override[4][8][3][11],
							 uint8_t** y_modes_out,
							 size_t* y_modes_count_out,
							 uint8_t** b_modes_out,
							 size_t* b_modes_count_out,
							 uint8_t** uv_modes_out,
							 size_t* uv_modes_count_out,
							 int16_t** coeffs_out,
							 size_t* coeffs_count_out,
							 uint8_t* qindex_out,
							 const EncVp8Segmentation* segmentation,
							 EncVp8LoopFilterParams* auto_filter_out,
							 const EncRdoModeHints* hints,
							 const EncBpredRdoTuning* tuning) {
	// This largely mirrors enc_vp8_encode_bpred_uv_sad_inloop(), but chooses
	// predictor modes using a quantization-aware distortion estimate:
	//   ftransform -> quantize -> dequant -> inverse transform -> reconstruct
	// and then score SSE vs original.
	if (!y_modes_out || !y_modes_count_out || !b_modes_out || !b_modes_count_out || !uv_modes_out || !uv_modes_count_out ||
	    !coeffs_out || !coeffs_count_out || !qindex_out) {
		errno = EINVAL;
		return -1;
	}
	*y_modes_out = NULL;
	*y_modes_count_out = 0;
	*b_modes_out = NULL;
	*b_modes_count_out = 0;
	*uv_modes_out = NULL;
	*uv_modes_count_out = 0;
	*coeffs_out = NULL;
	*coeffs_count_out = 0;
	*qindex_out = 0;
	if (!yuv || !yuv->y || !yuv->u || !yuv->v || yuv->width == 0 || yuv->height == 0) {
		errno = EINVAL;
		return -1;
	}

	const uint32_t w = yuv->width;
	const uint32_t h = yuv->height;
	const uint32_t mb_cols = (w + 15u) >> 4;
	const uint32_t mb_rows = (h + 15u) >> 4;
	const uint32_t mb_total = mb_cols * mb_rows;
	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	const size_t coeffs_total = (size_t)mb_total * coeffs_per_mb;
	if (mb_total == 0 || coeffs_total > (SIZE_MAX / sizeof(int16_t))) {
		errno = EOVERFLOW;
		return -1;
	}
	if (!enc_vp8_segmentation_valid(segmentation, mb_total)) {
		errno = EINVAL;
		return -1;
	}

	uint8_t* y_modes = (uint8_t*)malloc((size_t)mb_total);
	uint8_t* uv_modes = (uint8_t*)malloc((size_t)mb_total);
	uint8_t* b_modes = (uint8_t*)malloc((size_t)mb_total * 16u);
	if (!y_modes || !uv_modes || !b_modes) {
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		errno = ENOMEM;
		return -1;
	}

	int16_t* out = (int16_t*)malloc(coeffs_total * sizeof(int16_t));
	if (!out) {
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		errno = ENOMEM;
		return -1;
	}
	memset(out, 0, coeffs_total * sizeof(int16_t));

	EncVp8ReconPlanes recon;
	if (enc_vp8_recon_alloc(w, h, &recon) != 0) {
		free(out);
		free(y_modes);
		free(uv_modes);
		free(b_modes);
		return -1;
	}

	const int qindex = enc_vp8_qindex_from_quality_libwebp(quality);
	*qindex_out = (uint8_t)qindex;
	uint32_t lambda_mul = 1;
	uint32_t lambda_div = 1;
	int rate_mode = 0;
	int use_entropy_rate = 0;
	int use_dry_run_rate = 0;
	int use_entropy_signal = 0;
	int quant_mode = 0;
	uint32_t ac_deadzone_pct = 0;
	uint32_t satd_prune_k = 0;
	EncProfile* profile = tuning ? tuning->profile : NULL;
	const uint32_t satd_prune_min_qindex = 12;
	if (tuning) {
		lambda_mul = tuning->lambda_mul ? tuning->lambda_mul : 1;
		lambda_div = tuning->lambda_div ? tuning->lambda_div : 1;
		rate_mode = (int)tuning->rate_mode;
		use_entropy_rate = (rate_mode != 0);
		use_dry_run_rate = (rate_mode == 2);
		use_entropy_signal = (tuning->signal_mode == 1);
		quant_mode = (tuning->quant_mode == 1) ? 1 : 0;
		ac_deadzone_pct = tuning->ac_deadzone_pct;
		satd_prune_k = tuning->satd_prune_k;
	}
	if (hints && (satd_prune_k == 0 || satd_prune_k > 6)) satd_prune_k = 6;
	const int fractional = tuning && tuning->fractional;
	const int spectral = tuning ? tuning->spectral_quant : 0;
	const int contexts = tuning && tuning->contexts;
	const int tracing = tuning && tuning->trace_modes;
	EncTokenEdge top[1024]; // VP8's maximum coded width is 16383.
	if (contexts || tracing) {
		if (mb_cols > 1024) {
			enc_vp8_recon_free(&recon);
			free(out);
			free(y_modes);
			free(uv_modes);
			free(b_modes);
			errno = EINVAL;
			return -1;
		}
		memset(top, 0, mb_cols * sizeof(*top));
	}
	uint32_t ranges[VP8_MAX_TOKEN_PARTITIONS];
	for (unsigned i = 0; i < VP8_MAX_TOKEN_PARTITIONS; i++) ranges[i] = 255;
	EncVp8QuantFactors recon_factors[ENC_VP8_SEGMENT_COUNT];
	EncVp8QuantFactors quant_factors[ENC_VP8_SEGMENT_COUNT];
	const int segment_count = segmentation ? ENC_VP8_SEGMENT_COUNT : 1;
	for (int i = 0; i < segment_count; i++) {
		const int q = qindex + (segmentation ? segmentation->dq[i] : 0);
		EncVp8QuantFactors qf;
		enc_vp8_quant_factors_from_qindex(q, 0, 0, 0, 0, 0, &qf);
		recon_factors[i] = qf;
		if (tuning) {
			// Scale coefficient selection, never the signaled reconstruction steps.
			qf.y1_dc = rdo_scale_step_pct(qf.y1_dc, tuning->qscale_y_dc_pct);
			qf.y2_dc = rdo_scale_step_pct(qf.y2_dc, tuning->qscale_y_dc_pct);
			qf.y1_ac = rdo_scale_step_pct(qf.y1_ac, tuning->qscale_y_ac_pct);
			qf.y2_ac = rdo_scale_step_pct(qf.y2_ac, tuning->qscale_y_ac_pct);
			qf.uv_dc = rdo_scale_step_pct(qf.uv_dc, tuning->qscale_uv_dc_pct);
			qf.uv_ac = rdo_scale_step_pct(qf.uv_ac, tuning->qscale_uv_ac_pct);
		}
		quant_factors[i] = qf;
	}

	const uint32_t uv_w = (w + 1u) >> 1;
	const uint32_t uv_h = (h + 1u) >> 1;
	uint16_t bmode_bits_q8[10][10][10];
	uint8_t signal_order[10][10][10];
	const int ordered = use_entropy_signal && tuning && tuning->ordered;
	if (use_entropy_signal) {
		for (int a = 0; a < 10; a++) {
			for (int l = 0; l < 10; l++) {
				for (int m = 0; m < 10; m++) {
					bmode_bits_q8[a][l][m] = (uint16_t)enc_vp8_estimate_keyframe_bmode_bits_q8(a, l, m);
					if (ordered) {
						uint8_t* order = signal_order[a][l];
						int j = m;
						while (j && bmode_bits_q8[a][l][order[j - 1]] > bmode_bits_q8[a][l][m]) {
							order[j] = order[j - 1];
							j--;
						}
						order[j] = (uint8_t)m;
					}
				}
			}
		}
	}

	uint32_t ymode_min_bits_q8 = 0xFFFFFFFFu;
	for (int m = 0; m <= 4; m++) {
		const uint32_t bits_q8 = enc_vp8_estimate_keyframe_ymode_bits_q8(m);
		if (bits_q8 < ymode_min_bits_q8) ymode_min_bits_q8 = bits_q8;
	}
	uint32_t uv_mode_min_bits_q8 = 0xFFFFFFFFu;
	for (int m = 0; m <= 3; m++) {
		const uint32_t bits_q8 = enc_vp8_estimate_keyframe_uv_mode_bits_q8(m);
		if (bits_q8 < uv_mode_min_bits_q8) uv_mode_min_bits_q8 = bits_q8;
	}

	uint8_t src4[16];
	uint8_t pred4[16];
	uint8_t pred_u8[8 * 8];
	uint8_t pred_v8[8 * 8];
	uint8_t pred_u_tmp[8 * 8];
	uint8_t pred_v_tmp[8 * 8];

	for (uint32_t mby = 0; mby < mb_rows; ++mby) {
		EncTokenEdge left = {0};
		const unsigned partition = tracing ? vp8_token_partition_for_row(mby, tuning->trace_partitions) : 0;
		for (uint32_t mbx = 0; mbx < mb_cols; ++mbx) {
			const uint32_t x0 = mbx * 16u;
			const uint32_t y0 = mby * 16u;
			const uint32_t ux0 = mbx * 8u;
			const uint32_t uy0 = mby * 8u;
			const size_t mb_index = (size_t)mby * (size_t)mb_cols + (size_t)mbx;
			const unsigned segment = segmentation ? segmentation->ids[mb_index] : 0;
			const EncTokenEdge* lctx = contexts ? &left : NULL;
			const EncTokenEdge* actx = contexts ? &top[mbx] : NULL;
			const EncVp8QuantFactors qf = recon_factors[segment];
			const EncVp8QuantFactors quant = quant_factors[segment];
			y_modes[mb_index] = 4; // B_PRED
			// Rotate the sampled column instead of following a fixed row stride.
			EncProfile* sample = profile && (mb_index & 127u) == ((mb_index >> 7) * 73u & 127u) ? profile : NULL;
			if (sample) sample->sampled_mbs++;
			uint64_t sample_stage = enc_profile_start(sample != NULL);

			// --- UV (8x8) mode selection (quantization-aware SSE) ---
			int have_above_c = (mby > 0);
			int have_left_c = (mbx > 0);
			uint8_t A8u[8];
			uint8_t L8u[8];
			uint8_t A8v[8];
			uint8_t L8v[8];
			for (uint32_t i = 0; i < 8; i++) {
				A8u[i] = have_above_c ? recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				A8v[i] = have_above_c ? recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 + i)] : 127;
				L8u[i] = have_left_c ? recon.u[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
				L8v[i] = have_left_c ? recon.v[(size_t)(uy0 + i) * recon.uv_stride + (size_t)(ux0 - 1)] : 129;
			}
			uint8_t above_left_u = 127;
			uint8_t above_left_v = 127;
			if (have_above_c && have_left_c) {
				above_left_u = recon.u[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
				above_left_v = recon.v[(size_t)(uy0 - 1) * recon.uv_stride + (size_t)(ux0 - 1)];
			} else {
				uint8_t al = have_above_c ? 129 : 127;
				above_left_u = al;
				above_left_v = al;
			}

			uint32_t best_uv_sse = 0xFFFFFFFFu;
			Vp8I16Mode best_uv_mode = VP8_I16_DC_PRED;
			int16_t best_ublk[4][16];
			int16_t best_vblk[4][16];
			uint8_t best_pred_u8[8 * 8];
			uint8_t best_pred_v8[8 * 8];
			int best_uv_inited = 0;
			const uint32_t base_lambda = rdo_lambda_from_qindex(qf.qindex, lambda_mul, lambda_div);
			uint32_t lambda_uv = tuning && tuning->step_lambda ?
			    rdo_lambda_from_qindex((uint8_t)((qf.uv_ac + qf.uv_dc) / 2), lambda_mul, lambda_div) : base_lambda;
			if (tuning && tuning->uv_discount) lambda_uv -= lambda_uv / 8;

			for (Vp8I16Mode mode = VP8_I16_DC_PRED; mode <= VP8_I16_TM_PRED; mode++) {
				pred8x8_build(pred_u_tmp, mode, A8u, L8u, have_above_c, have_left_c, 127, 129, above_left_u);
				pred8x8_build(pred_v_tmp, mode, A8v, L8v, have_above_c, have_left_c, 127, 129, above_left_v);

				uint32_t sse = 0;
				uint32_t rate = 0;
				if (use_entropy_signal) {
					const uint32_t bits_q8 = enc_vp8_estimate_keyframe_uv_mode_bits_q8((int)mode);
					if (fractional) sse += rate_penalty(lambda_uv, bits_q8 - uv_mode_min_bits_q8, 1);
					else rate += rdo_rate_from_mode_bits_q8(bits_q8 - uv_mode_min_bits_q8);
				} else {
					rate += rdo_uv_mode_signal_cost(mode);
				}
				uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
				uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
				int16_t ublk_tmp[4][16];
				int16_t vblk_tmp[4][16];

				for (uint32_t n = 0; n < 4; ++n) {
					const uint32_t bx = (n & 1u) * 4u;
					const uint32_t by = (n >> 1) * 4u;

					fill4x4_clamped(src4, yuv->u, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
					pred8_fill4x4(pred4, pred_u_tmp, bx, by);
					enc_vp8_ftransform4x4(src4, 4, pred4, 4, ublk_tmp[n]);
					rdo_quantize4x4_inplace(ublk_tmp[n], quant.uv_dc, quant.uv_ac, quant_mode, ac_deadzone_pct);
					int16_t res[16];
					refine_dc_quant4x4(ublk_tmp[n], qf.uv_dc, qf.uv_ac, src4, pred4, res);
					if (tuning && tuning->chroma_target)
						try_chroma_target(tuning->chroma_target->u, yuv, ux0 + bx, uy0 + by, src4, pred4,
						                  &quant, &qf, quant_mode, ac_deadzone_pct, ublk_tmp[n], res);
					if (use_entropy_rate && !use_dry_run_rate) {
						uint8_t has = 0;
						uint8_t left_has = (bx == 0) ? 0 : u_has[by >> 2][(bx >> 2) - 1];
						uint8_t above_has = (by == 0) ? 0 : u_has[(by >> 2) - 1][bx >> 2];
						rate += rdo_rate_from_token_bits_q8(
							enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
								2,
								0,
								left_has,
								above_has,
								ublk_tmp[n],
								&has,
								coeff_probs_override));
						u_has[by >> 2][bx >> 2] = has;
					} else if (!use_entropy_rate) {
						rate += rdo_rate_proxy4x4(ublk_tmp[n]);
					}
					sse += sse4x4_src_vs_recon(src4, pred4, res);
				}
				for (uint32_t n = 0; n < 4; ++n) {
					const uint32_t bx = (n & 1u) * 4u;
					const uint32_t by = (n >> 1) * 4u;

					fill4x4_clamped(src4, yuv->v, yuv->uv_stride, uv_w, uv_h, ux0 + bx, uy0 + by);
					pred8_fill4x4(pred4, pred_v_tmp, bx, by);
					enc_vp8_ftransform4x4(src4, 4, pred4, 4, vblk_tmp[n]);
					rdo_quantize4x4_inplace(vblk_tmp[n], quant.uv_dc, quant.uv_ac, quant_mode, ac_deadzone_pct);
					int16_t res[16];
					refine_dc_quant4x4(vblk_tmp[n], qf.uv_dc, qf.uv_ac, src4, pred4, res);
					if (tuning && tuning->chroma_target)
						try_chroma_target(tuning->chroma_target->v, yuv, ux0 + bx, uy0 + by, src4, pred4,
						                  &quant, &qf, quant_mode, ac_deadzone_pct, vblk_tmp[n], res);
					if (use_entropy_rate && !use_dry_run_rate) {
						uint8_t has = 0;
						uint8_t left_has = (bx == 0) ? 0 : v_has[by >> 2][(bx >> 2) - 1];
						uint8_t above_has = (by == 0) ? 0 : v_has[(by >> 2) - 1][bx >> 2];
						rate += rdo_rate_from_token_bits_q8(
							enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
								2,
								0,
								left_has,
								above_has,
								vblk_tmp[n],
								&has,
								coeff_probs_override));
						v_has[by >> 2][bx >> 2] = has;
					} else if (!use_entropy_rate) {
						rate += rdo_rate_proxy4x4(vblk_tmp[n]);
					}
					sse += sse4x4_src_vs_recon(src4, pred4, res);
				}

				// If using dry-run rate, add an actual bool-encoder bitcount for just the UV tokens.
				if (use_dry_run_rate) {
					int16_t mb_coeffs_uv[16 + (16 * 16) + (4 * 16) + (4 * 16)];
					memset(mb_coeffs_uv, 0, sizeof(mb_coeffs_uv));
					int16_t* dst_uv = mb_coeffs_uv + 16 + (16 * 16);
					for (int n = 0; n < 4; n++) {
						for (int i = 0; i < 16; i++) dst_uv[i] = ublk_tmp[n][i];
						dst_uv += 16;
					}
					for (int n = 0; n < 4; n++) {
						for (int i = 0; i < 16; i++) dst_uv[i] = vblk_tmp[n][i];
						dst_uv += 16;
					}
					uint32_t range = 255;
					const uint32_t bits_q8 = enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(
					    4, mb_coeffs_uv, coeff_probs_override, lctx, actx, fractional ? &range : NULL);
					sse += rate_penalty(lambda_uv, bits_q8, fractional);
				}

				uint32_t cost = sse + (uint32_t)((uint64_t)lambda_uv * (uint64_t)rate);
				if (!best_uv_inited || cost < best_uv_sse) {
					best_uv_inited = 1;
					best_uv_sse = cost;
					best_uv_mode = mode;
					memcpy(best_pred_u8, pred_u_tmp, sizeof(best_pred_u8));
					memcpy(best_pred_v8, pred_v_tmp, sizeof(best_pred_v8));
					for (int n = 0; n < 4; n++) {
						for (int i = 0; i < 16; i++) best_ublk[n][i] = ublk_tmp[n][i];
						for (int i = 0; i < 16; i++) best_vblk[n][i] = vblk_tmp[n][i];
					}
				}
			}
			if (!best_uv_inited) {
				best_uv_mode = VP8_I16_DC_PRED;
				memset(best_pred_u8, 127, sizeof(best_pred_u8));
				memset(best_pred_v8, 127, sizeof(best_pred_v8));
				memset(best_ublk, 0, sizeof(best_ublk));
				memset(best_vblk, 0, sizeof(best_vblk));
			}

			memcpy(pred_u8, best_pred_u8, sizeof(pred_u8));
			memcpy(pred_v8, best_pred_v8, sizeof(pred_v8));
			if (tuning && (tuning->ac_trellis & ENC_TRELLIS_UV)) {
				const uint64_t trellis_start = enc_profile_start(sample != NULL);
				trellis_fixed_prediction(best_ublk, 2, NULL, yuv->u, yuv->uv_stride, uv_w, uv_h,
				                         ux0, uy0, pred_u8, 8, qf.uv_dc, qf.uv_ac, lambda_uv, coeff_probs_override, NULL,
				                         tuning->ac_trellis & ENC_TRELLIS_FAST);
				trellis_fixed_prediction(best_vblk, 2, NULL, yuv->v, yuv->uv_stride, uv_w, uv_h,
				                         ux0, uy0, pred_v8, 8, qf.uv_dc, qf.uv_ac, lambda_uv, coeff_probs_override, NULL,
				                         tuning->ac_trellis & ENC_TRELLIS_FAST);
				ENC_PROFILE_ADD(sample, sample_trellis_ns, trellis_start);
			}
			uv_modes[mb_index] = (uint8_t)best_uv_mode;
			ENC_PROFILE_ADD(sample, sample_uv_ns, sample_stage);
			sample_stage = enc_profile_start(sample != NULL);

			uint32_t lambda_y = base_lambda;
			const int protected_edge = segmentation && segmentation->dq[segment] < 0;
			const int band = spectral == 4 && !protected_edge ? 0 : spectral;
			int y_quant_mode = band ? (band == 3 ? 3 : 2) : quant_mode;
			uint32_t y_deadzone = y_quant_mode >= 2 ? 10 : ac_deadzone_pct;
			int weight = tuning && tuning->frequency == 4 ? 16 : 4;
			if (tuning && (tuning->local_lambda || tuning->frequency == 3 || tuning->edit || band >= 2)) {
				const EncPhotoFeatures f = enc_photo_features(yuv, x0, y0);
				const unsigned mask = f.activity * 256u / (256u + f.direction + f.chroma);
				const unsigned scale = 64 * mask / (mask + 64);
				weight = 8 - (int)(scale / 9);
				if (band >= 2)
					y_deadzone = f.direction >= 96 || f.gradient * 4 < (unsigned)qf.y1_ac ? 5 : 10;
				if (band == 4) {
					// Limit spectral edits to the finer segment; preserve sharp upper bands.
					if (f.high > f.gradient) {
						y_quant_mode = quant_mode;
						y_deadzone = ac_deadzone_pct;
					} else if (f.direction >= 96) {
						y_quant_mode = 3;
					}
				}
				if (tuning->local_lambda) {
					unsigned factor = 224 + scale;
					if (tuning->local_lambda == 2) {
						if (f.direction >= 96 || f.gradient < 4) factor = 240;
						else if (f.high > f.gradient) factor = 288;
					}
					lambda_y = (uint32_t)(((uint64_t)base_lambda * factor + 128) >> 8);
				}
			}
			if (tuning && tuning->spatial) {
				const unsigned activity = enc_vp8_luma_activity(yuv, x0, y0);
				if (activity < 32) lambda_y -= lambda_y / 8;
				else if (activity > 256) lambda_y += lambda_y / 8;
			}
			const uint32_t lambda_i4 = tuning && tuning->step_lambda ?
			    rdo_lambda_from_qindex((uint8_t)((qf.y1_dc + qf.y1_ac) / 2), lambda_mul, lambda_div) : lambda_y;
			const unsigned lookahead = tuning && (!tuning->edge_pair || protected_edge) ? tuning->lookahead_width : 0;
			uint8_t* u = recon.u + (size_t)uy0 * recon.uv_stride + ux0;
			uint8_t* v = recon.v + (size_t)uy0 * recon.uv_stride + ux0;
			reconstruct_uv(u, recon.uv_stride, pred_u8, best_ublk, &qf);
			reconstruct_uv(v, recon.uv_stride, pred_v8, best_vblk, &qf);
			const int display = tuning && tuning->score_rgb && protected_edge && x0 + 16 <= w && y0 + 16 <= h;
			uint8_t uf[64], vf[64];
			if (display) {
				for (unsigned i = 0; i < 8; i++) {
					memcpy(uf + i * 8, u + i * recon.uv_stride, 8);
					memcpy(vf + i * 8, v + i * recon.uv_stride, 8);
				}
				enc_vp8_filter_internal(uf, 8, 8, tuning->score_filter_level);
				enc_vp8_filter_internal(vf, 8, 8, tuning->score_filter_level);
			}
			const int peak = tuning && tuning->luma_peak && protected_edge &&
			    enc_photo_features(yuv, x0, y0).chroma >= 8;
			const EncBpredSearch search = {coeff_probs_override, sample, lambda_i4,
			    qf.y1_dc, qf.y1_ac, quant.y1_dc, quant.y1_ac, y_quant_mode, y_deadzone, use_entropy_rate,
			    fractional, tuning ? tuning->texture : 0, tuning ? tuning->frequency : 0, weight, peak};
			const unsigned gap = tuning ? tuning->shortlist_gap_pct : 0;
			const int trace = tuning && tuning->trace_modes &&
			    (mb_index & 127u) == ((mb_index >> 7) * 73u & 127u);

			// --- I16 (16x16) with quant-aware RDO ---
			uint32_t best_cost_i16 = 0xFFFFFFFFu;
			uint32_t best_i16_sse = 0;
			Vp8I16Mode best_i16_mode = VP8_I16_DC_PRED;
			int16_t best_i16_y2[16];
			int16_t best_i16_yblk[16][16];
			uint8_t best_i16_recon_y[16 * 16];
			int best_i16_inited = 0;

			// Build neighbor vectors from reconstructed luma.
			uint8_t A16[16];
			uint8_t L16[16];
			int have_above = (mby > 0);
			int have_left = (mbx > 0);
			for (uint32_t i = 0; i < 16; i++) {
				A16[i] = have_above ? recon.y[(size_t)(y0 - 1) * recon.y_stride + (size_t)(x0 + i)] : 127;
				L16[i] = have_left ? recon.y[(size_t)(y0 + i) * recon.y_stride + (size_t)(x0 - 1)] : 129;
			}
			uint8_t above_left = 127;
			if (have_above && have_left) {
				above_left = recon.y[(size_t)(y0 - 1) * recon.y_stride + (size_t)(x0 - 1)];
			} else {
				above_left = have_above ? 129 : 127;
			}

			uint8_t pred_tmp[16 * 16];
			uint8_t ref4[16];
			int16_t tmp[16][16];
			int16_t y2[16];
			int16_t y2_deq[16];
			int16_t y_dc16[16];
			uint8_t recon_y_tmp[16 * 16];
			uint8_t source_y[16][16];
			for (unsigned n = 0; n < 16; n++)
				fill4x4_clamped(source_y[n], yuv->y, yuv->y_stride, w, h, x0 + 4 * (n & 3), y0 + 4 * (n >> 2));

			for (Vp8I16Mode mode = VP8_I16_DC_PRED; mode <= VP8_I16_TM_PRED; mode++) {
				pred16x16_build(pred_tmp, mode, A16, L16, have_above, have_left, 127, 129, above_left);

				// Forward transforms, collecting DCs into Y2.
				for (uint32_t n = 0; n < 16; ++n) {
					const uint32_t bx = (n & 3u) * 4u;
					const uint32_t by = (n >> 2) * 4u;
					pred16_fill4x4(ref4, pred_tmp, bx, by);
					enc_vp8_ftransform4x4(source_y[n], 4, ref4, 4, tmp[n]);
				}
				enc_vp8_ftransform_wht(&tmp[0][0], y2);
				for (int n = 0; n < 16; ++n) tmp[n][0] = 0;

				// Quantize Y2 and Y blocks.
				int16_t y2q[16];
				for (int i = 0; i < 16; ++i) y2q[i] = y2[i];
				rdo_quantize4x4_inplace(y2q, quant.y2_dc, quant.y2_ac, 0, 0);
				if (tuning && (tuning->ac_trellis & ENC_TRELLIS_Y2)) {
					// The WHT doubles coefficient amplitude, so scale rate by four.
					enc_vp8_trellis(y2q, y2, qf.y2_dc, qf.y2_ac, 1, 0, 0, 0,
					                lambda_y * 4u, coeff_probs_override);
				}
				for (int i = 0; i < 16; ++i) y2[i] = y2q[i];
				for (int n = 0; n < 16; ++n) {
					rdo_quantize4x4_inplace(tmp[n], quant.y1_dc, quant.y1_ac, y_quant_mode, y_deadzone);
				}

				// Rate term.
				uint32_t rate = 0;
				uint32_t token_cost = 0;
				if (use_entropy_signal) {
					const uint32_t bits_q8 = enc_vp8_estimate_keyframe_ymode_bits_q8((int)mode);
					if (fractional) token_cost = rate_penalty(lambda_y, bits_q8 - ymode_min_bits_q8, 1);
					else rate += rdo_rate_from_mode_bits_q8(bits_q8 - ymode_min_bits_q8);
				} else {
					rate += rdo_ymode_signal_cost((uint8_t)mode);
				}
				if (use_entropy_rate) {
					if (!use_dry_run_rate) {
						uint32_t bits_q8 = 0;
						bits_q8 += enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
							1, 0, 0, 0, y2, NULL, coeff_probs_override);
						uint8_t above_y[4] = {0, 0, 0, 0};
						uint8_t left_y[4] = {0, 0, 0, 0};
						uint8_t y_has[4][4];
						for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;
						for (int rr = 0; rr < 4; rr++) {
							for (int cc = 0; cc < 4; cc++) {
								uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
								uint8_t above_has = (rr == 0) ? above_y[cc] : y_has[rr - 1][cc];
								uint8_t has = 0;
								bits_q8 += enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
									0, 1, left_has, above_has, tmp[rr * 4 + cc], &has, coeff_probs_override);
								y_has[rr][cc] = has;
							}
						}
						rate += rdo_rate_from_token_bits_q8(bits_q8);
					} else {
						int16_t mb_coeffs_i16[16 + (16 * 16) + (4 * 16) + (4 * 16)];
						int16_t* dst = mb_coeffs_i16;
						for (int i = 0; i < 16; i++) dst[i] = y2[i];
						dst += 16;
						for (int n = 0; n < 16; n++) {
							for (int i = 0; i < 16; i++) dst[i] = tmp[n][i];
							dst += 16;
						}
						for (int n = 0; n < 4; n++) {
							for (int i = 0; i < 16; i++) dst[i] = best_ublk[n][i];
							dst += 16;
						}
						for (int n = 0; n < 4; n++) {
							for (int i = 0; i < 16; i++) dst[i] = best_vblk[n][i];
							dst += 16;
						}
						uint32_t range = 255;
						const uint32_t bits_q8 = enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(
						    (int)mode, mb_coeffs_i16, coeff_probs_override, lctx, actx, fractional ? &range : NULL);
						token_cost += rate_penalty(lambda_y, bits_q8, fractional);
					}
				} else {
					rate += rdo_rate_weight_y2(rdo_rate_proxy4x4(y2));
					for (int n = 0; n < 16; ++n) rate += rdo_rate_proxy4x4(tmp[n]);
				}

				const uint32_t rate_cost = token_cost + (uint32_t)((uint64_t)lambda_y * rate);
				// With automatic lambda the cost cannot wrap. Earlier I16 modes win ties.
				const int bound = tuning && tuning->bound_i16 && best_i16_inited && lambda_y <= 8192;
				if (bound && rate_cost >= best_cost_i16) continue;
				// Distortion: reconstruct and SSE vs source.
				for (int i = 0; i < 16; ++i) y2_deq[i] = y2[i];
				dequant4x4_inplace(y2_deq, qf.y2_dc, qf.y2_ac);
				inv_wht4x4(y2_deq, y_dc16);

				uint32_t sse_mb = 0;
				for (uint32_t n = 0; n < 16; ++n) {
					int16_t block_coeffs[16];
					dequant_i16_luma(tmp[n], y_dc16[n], qf.y1_ac, block_coeffs);
					int16_t res[16];
					inv_dct4x4(block_coeffs, res);
					const uint32_t bx = (uint32_t)(n & 3) * 4u;
					const uint32_t by = (uint32_t)(n >> 2) * 4u;
					pred16_fill4x4(ref4, pred_tmp, bx, by);
					if (search.peak) sse_mb += peak_error(source_y[n], ref4, res);
					if (search.texture) sse_mb += texture_error(source_y[n], ref4, res) * search.texture / 16;
					if (search.frequency) sse_mb += frequency_error(source_y[n], ref4, res, search.frequency, weight);
					for (uint32_t dy = 0; dy < 4; ++dy) {
						for (uint32_t dx = 0; dx < 4; ++dx) {
							const int idx = (int)(dy * 4u + dx);
							int32_t v = (int32_t)ref4[idx] + (int32_t)res[idx];
							uint8_t r = clamp255_i32(v);
							recon_y_tmp[(by + dy) * 16u + (bx + dx)] = r;
							int d = (int)source_y[n][idx] - (int)r;
							sse_mb += (uint32_t)(d * d);
						}
					}
					if (bound && rate_cost + sse_mb >= best_cost_i16) break;
				}

				uint32_t cost = sse_mb + rate_cost;
				if (!best_i16_inited || cost < best_cost_i16) {
					best_i16_inited = 1;
					best_cost_i16 = cost;
					best_i16_sse = sse_mb;
					best_i16_mode = mode;
					for (int i = 0; i < 16; ++i) best_i16_y2[i] = y2[i];
					for (int n = 0; n < 16; ++n) {
						for (int i = 0; i < 16; ++i) best_i16_yblk[n][i] = tmp[n][i];
					}
					memcpy(best_i16_recon_y, recon_y_tmp, sizeof(best_i16_recon_y));
				}
			}
			if (!best_i16_inited) {
				memset(best_i16_y2, 0, sizeof(best_i16_y2));
				memset(best_i16_yblk, 0, sizeof(best_i16_yblk));
				memset(best_i16_recon_y, 127, sizeof(best_i16_recon_y));
			}

			ENC_PROFILE_ADD(sample, sample_i16_ns, sample_stage);
			sample_stage = enc_profile_start(sample != NULL);

			// --- B_PRED (4x4) with quant-aware RDO ---
			uint32_t partial_sse = 0, partial_modes = 0;
			int stopped = 0;
			const int early = tuning && tuning->early_i16 && use_dry_run_rate && lambda_y <= 8192;
			uint32_t cost_bpred = 0;
			uint32_t branch_range = ranges[partition];
			uint32_t bpred_signal_bits_q8 = 0;
			uint8_t y_has_sel[4][4];
			for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has_sel[rr][cc] = 0;
			uint8_t cand_b_modes[16];
			int16_t cand_y_coeffs[16][16];
			for (uint32_t sb_r = 0; sb_r < 4 && !stopped; sb_r++) {
				for (uint32_t sb_c = 0; sb_c < 4; sb_c++) {
					const uint32_t sx = x0 + sb_c * 4u;
					const uint32_t sy = y0 + sb_r * 4u;

					uint8_t A8[9];
					uint8_t L4[4];
					bpred_above(&recon, sx, sy, x0, y0, sb_c, A8);

					if (sx == 0) {
						for (uint32_t i = 0; i < 4; i++) L4[i] = 129;
					} else {
						for (uint32_t i = 0; i < 4; i++) {
							uint32_t row = sy + i;
							uint32_t max_row = recon.mb_rows * 16u;
							if (max_row && row >= max_row) row = max_row - 1u;
							L4[i] = recon.y[(size_t)row * recon.y_stride + (size_t)(sx - 1)];
						}
					}

					const uint32_t blk = sb_r * 4u + sb_c;
					memcpy(src4, source_y[blk], sizeof(src4));
					const uint16_t* mode_bits_q8 = NULL;
					const uint8_t* order = NULL;
					if (use_entropy_signal) {
						const unsigned a = sb_r != 0 ? cand_b_modes[blk - 4u] :
						                   mby != 0 ? rdo_neighbor_bmode(y_modes, b_modes, mb_index - mb_cols, 12u + sb_c) : B_DC_PRED;
						const unsigned l = sb_c != 0 ? cand_b_modes[blk - 1u] :
						                   mbx != 0 ? rdo_neighbor_bmode(y_modes, b_modes, mb_index - 1u, sb_r * 4u + 3u) : B_DC_PRED;
						mode_bits_q8 = bmode_bits_q8[a][l];
						if (ordered) order = signal_order[a][l];
					}

					const uint8_t incoming_l = sb_c ? y_has_sel[sb_r][sb_c - 1] :
					    (contexts || trace) ? left.y[sb_r] : 0;
					const uint8_t incoming_a = sb_r ? y_has_sel[sb_r - 1][sb_c] :
					    (contexts || trace) ? top[mbx].y[sb_c] : 0;
					const uint8_t left_has_ctx = sb_c || contexts ? incoming_l : 0;
					const uint8_t above_has_ctx = sb_r || contexts ? incoming_a : 0;
					const unsigned beam = lookahead > 1 && !(sb_c & 1u) && sx + 4 < w ? lookahead : search.peak ? 2 : 1;

					int cand_modes_sorted[10];
					int cand_modes_count = 0;
					uint32_t satd_by_mode[10];
					const int shortlist = (gap || (satd_prune_k > 0 && satd_prune_k < 10)) &&
					    (uint32_t)qf.qindex >= satd_prune_min_qindex;
					if (trace || shortlist) {
						for (Vp8BMode m = B_DC_PRED; m <= B_HU_PRED; m++) {
							bpred4x4(pred4, &A8[1], L4, m);
							satd_by_mode[(int)m] = satd4x4_src_vs_pred(src4, pred4);
						}
					}
					if (shortlist) {
						for (Vp8BMode m = B_DC_PRED; m <= B_HU_PRED; m++) {
							int pos = cand_modes_count;
							while (pos > 0) {
								const int prev = cand_modes_sorted[pos - 1];
								const uint32_t s_new = satd_by_mode[(int)m];
								const uint32_t s_prev = satd_by_mode[prev];
								if (s_new > s_prev) break;
								if (s_new == s_prev && (int)m > prev) break;
								cand_modes_sorted[pos] = cand_modes_sorted[pos - 1];
								pos--;
							}
							cand_modes_sorted[pos] = (int)m;
							cand_modes_count++;
						}
						if (gap) {
							const uint32_t best_satd = satd_by_mode[cand_modes_sorted[0]];
							const uint32_t threshold = best_satd + ((best_satd + 32u) * gap) / 100u;
							cand_modes_count = 2;
							while (cand_modes_count < 10 && satd_by_mode[cand_modes_sorted[cand_modes_count]] <= threshold)
								cand_modes_count++;
						} else {
							cand_modes_count = (int)satd_prune_k;
						}
						if (hints && hints->y_modes[mb_index] == 4) {
							const int prior = hints->b_modes[16u * mb_index + blk];
							int present = 0;
							for (int i = 0; i < cand_modes_count; i++) present |= cand_modes_sorted[i] == prior;
							if (!present) cand_modes_sorted[cand_modes_count++] = prior;
						}
					} else {
						for (Vp8BMode m = B_DC_PRED; m <= B_HU_PRED; m++) cand_modes_sorted[cand_modes_count++] = (int)m;
					}

					EncBpredCandidate candidates[4];
					unsigned count = 0;
					CandidateTrace audit;
					if (trace) audit.adaptive_trials = 10;
					for (int mi = 0; mi < cand_modes_count; mi++) {
						if (mi == 4 && trace && mode_bits_q8 && candidates[0].cost <= lambda_i4)
							audit.adaptive_trials = 4;
						if (mi == 4 && mode_bits_q8 && tuning && tuning->expansion && candidates[0].cost <= lambda_i4) {
							if (sample) sample->skipped_modes += 6;
							break;
						}
						// In natural mode order, the remaining proxy signals cost
						// at least one lambda after DC and two after HE. Ties keep
						// the earlier candidate. The optional third unit is learned.
						if (!shortlist && !mode_bits_q8 && beam == 1 && lambda_i4 < (1u << 19) &&
						    (mi == 1 || mi == 4)) {
							const unsigned units = mi == 1 ? 1u :
							    (trace || (tuning && tuning->adaptive_search)) && qf.qindex >= 12 ? 3u : 2u;
							if (candidates[0].cost <= lambda_i4 * units) {
								if (!trace) {
									if (sample) sample->skipped_modes += (uint32_t)(10 - mi);
									break;
								}
								if (audit.adaptive_trials == 10) audit.adaptive_trials = (unsigned)mi;
							}
						}
						const Vp8BMode mode = order ? (Vp8BMode)order[mi] : (Vp8BMode)cand_modes_sorted[mi];
						EncBpredCandidate candidate;
						uint32_t cutoff = !trace && count == beam ? candidates[beam - 1].cost : UINT32_MAX;
						if (order && count) {
							// Only strict loss rules out ties with a lower original mode ID.
							if (((uint64_t)lambda_i4 * mode_bits_q8[mode] >> 11) > cutoff) {
								if (sample) sample->skipped_modes += (unsigned)(10 - mi);
								break;
							}
							if (mode < candidates[0].mode && cutoff < UINT32_MAX) cutoff++;
						}
						if (!bpred_candidate(&search, src4, A8, L4, mode_bits_q8, left_has_ctx,
						                     above_has_ctx, mode, cutoff, &candidate,
						                     count && mode_bits_q8 && tuning && tuning->duplicate ? candidates : NULL)) continue;
						if (trace) {
							audit.cost[mode] = candidate.cost;
							audit.distortion[mode] = candidate.distortion;
							audit.estimated[mode] = enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
							    3, 0, left_has_ctx, above_has_ctx, candidate.coeff, NULL, coeff_probs_override);
							audit.next_range[mode] = branch_range;
							audit.replay[mode] = enc_vp8_replay_bpred(&audit.next_range[mode], incoming_l,
							    incoming_a, candidate.coeff, coeff_probs_override);
							audit.signal[mode] = mode_bits_q8 ? mode_bits_q8[mode] : rdo_bmode_signal_cost(mode) << 11;
						}
						if (order && count && candidate.cost == candidates[0].cost && mode < candidates[0].mode)
							candidates[0] = candidate;
						else keep_bpred_candidate(candidates, beam, &count, &candidate);
					}
					if (trace) branch_range = audit.next_range[candidates[0].mode];
					if (trace && trace_bpred_costs(satd_by_mode, &audit, (uint32_t)mb_index, blk,
					                             coeff_probs_override ? 2 : 1, qf.qindex, incoming_l, incoming_a,
					                             lambda_i4, candidates[0].mode) != 0) {
						enc_vp8_recon_free(&recon);
						free(out);
						free(y_modes);
						free(b_modes);
						free(uv_modes);
						return -1;
					}
					unsigned winner = 0;
					if (search.peak) {
						for (unsigned i = 0; i < count; i++) {
							retry_peak(&candidates[i], &search, src4, left_has_ctx, above_has_ctx);
							if (candidates[i].cost < candidates[winner].cost) winner = i;
						}
					} else if (count > 1 && (!tuning->close_lookahead ||
					    candidates[1].cost - candidates[0].cost <=
					        (tuning->tight_pair ? lambda_i4 / 4 : lambda_i4))) {
						uint8_t next[16], above[9];
						fill4x4_clamped(next, yuv->y, yuv->y_stride, w, h, sx + 4, sy);
						bpred_above(&recon, sx + 4, sy, x0, y0, sb_c + 1, above);
						const unsigned a = sb_r ? cand_b_modes[blk - 3] : mby ?
						    rdo_neighbor_bmode(y_modes, b_modes, mb_index - mb_cols, 13u + sb_c) : B_DC_PRED;
						const unsigned above_has = sb_r ? y_has_sel[sb_r - 1][sb_c + 1] : 0;
						const unsigned offset = sb_r * 16 + sb_c * 2;
						const uint8_t* input = display ? tuning->score_rgb + ((size_t)sy * w + sx) * tuning->rgb_channels : NULL;
						uint64_t best_pair = UINT64_MAX;
						for (unsigned i = 0; i < count; i++) {
							const EncBpredCandidate* branch = &candidates[i];
							const uint16_t* bits = use_entropy_signal ? bmode_bits_q8[a][branch->mode] : NULL;
							const uint64_t pair = lookahead_cost(&search, branch, next, above, bits, above_has,
							    tuning, input, w * tuning->rgb_channels, uf + offset, vf + offset);
							if (pair < best_pair) {
								best_pair = pair;
								winner = i;
							}
						}
					}
					EncBpredCandidate* best = &candidates[winner];
					if (lookahead && !blk && mbx && mby && tuning->retain_ac)
						retain_low_ac(best, &search, src4, left_has_ctx, above_has_ctx);

					if (tuning && ((tuning->ac_trellis & ENC_TRELLIS_BPRED) || tuning->tail_edit)) {
						const uint64_t trellis_start = enc_profile_start(sample != NULL);
						int changed = !tuning->tail_edit && try_ac_trellis(best->coeff, src4, best->pred, qf.y1_dc, qf.y1_ac, 3, 0,
						                   left_has_ctx, above_has_ctx, lambda_y, coeff_probs_override, best->res, best->res,
						                   tuning->ac_trellis);
						if (tuning->edit || tuning->tail_edit) {
							const uint64_t start = enc_profile_start(sample != NULL);
							const int edited = edit_ac(best, &search, src4, left_has_ctx, above_has_ctx, tuning->tail_edit);
							if (sample) {
								sample->edit_trials++;
								sample->edits += edited;
							}
							ENC_PROFILE_ADD(sample, edit_ns, start);
							changed |= edited;
						}
						if (changed) {
							best->has = 0;
							best->distortion = sse4x4_src_vs_recon(src4, best->pred, best->res);
							if (search.frequency) best->distortion += frequency_error(src4, best->pred, best->res,
							                                                         search.frequency, weight);
							if (search.texture) best->distortion += texture_error(src4, best->pred, best->res) * search.texture / 16;
							for (int i = 0; i < 16; i++) best->has |= (uint8_t)(best->coeff[i] != 0);
						}
						ENC_PROFILE_ADD(sample, sample_trellis_ns, trellis_start);
					}
					cand_b_modes[blk] = (uint8_t)best->mode;
					if (sample) sample->zero_blocks += !best->has;
					partial_sse += best->distortion;
					if (mode_bits_q8) bpred_signal_bits_q8 += mode_bits_q8[best->mode];
					if (early) {
						// Only committed distortion and signaling are lower bounds on
						// the final dry run. B_PRED wins ties, so require strict loss.
						partial_modes += mode_bits_q8 ? mode_bits_q8[best->mode] :
						                 rdo_bmode_signal_cost(best->mode) << 11;
						if (partial_sse + (((uint64_t)lambda_y * partial_modes) >> 11) > best_cost_i16) {
							stopped = 1;
							if (profile) profile->early_blocks += 15u - blk;
							break;
						}
					}
					memcpy(cand_y_coeffs[blk], best->coeff, sizeof(best->coeff));
					y_has_sel[sb_r][sb_c] = best->has;
					cost_bpred += best->cost;

					// Reconstruct into recon.y for correct intra context within this macroblock.
					for (uint32_t dy = 0; dy < 4; dy++) {
						uint8_t* row = recon.y + (size_t)(sy + dy) * recon.y_stride + (size_t)sx;
						for (uint32_t dx = 0; dx < 4; dx++) {
							int32_t v = best->pred[dy * 4u + dx] + best->res[dy * 4u + dx];
							row[dx] = clamp255_i32(v);
						}
					}
				}
			}
			if (use_entropy_signal) {
				const uint32_t bits_q8 = enc_vp8_estimate_keyframe_ymode_bits_q8(4);
				cost_bpred += (uint32_t)((uint64_t)lambda_y * (uint64_t)rdo_rate_from_mode_bits_q8(bits_q8 - ymode_min_bits_q8));
			} else {
				cost_bpred += (uint32_t)((uint64_t)lambda_y * (uint64_t)rdo_ymode_signal_cost(4));
			}
			ENC_PROFILE_ADD(sample, sample_bpred_ns, sample_stage);

			// Decide macroblock luma mode and commit coeffs + recon.
			uint32_t cost_bpred_cmp = cost_bpred;
			if (use_dry_run_rate && !stopped) {
				// Recompute B_PRED macroblock cost using a dry-run token bitcount (mode selection inside
				// the macroblock was still driven by the usual estimator; this improves the I16 vs B_PRED decision).
				uint32_t rate = 0;
				if (use_entropy_signal) {
					const uint32_t bits_q8 = enc_vp8_estimate_keyframe_ymode_bits_q8(4);
					if (fractional) bpred_signal_bits_q8 += bits_q8 - ymode_min_bits_q8;
					else rate += rdo_rate_from_mode_bits_q8(bits_q8 - ymode_min_bits_q8);
				} else {
					rate += rdo_ymode_signal_cost(4);
				}
				if (!use_entropy_signal) {
					for (unsigned i = 0; i < 16; i++) rate += rdo_bmode_signal_cost((Vp8BMode)cand_b_modes[i]);
				}
				int16_t mb_coeffs_bp[16 + (16 * 16) + (4 * 16) + (4 * 16)];
				memset(mb_coeffs_bp, 0, 16 * sizeof(int16_t));
				int16_t* dst = mb_coeffs_bp + 16;
				for (int n = 0; n < 16; n++) {
					for (int i = 0; i < 16; i++) dst[i] = cand_y_coeffs[n][i];
					dst += 16;
				}
				for (int n = 0; n < 4; n++) {
					for (int i = 0; i < 16; i++) dst[i] = best_ublk[n][i];
					dst += 16;
				}
				for (int n = 0; n < 4; n++) {
					for (int i = 0; i < 16; i++) dst[i] = best_vblk[n][i];
					dst += 16;
				}
				uint32_t range = 255;
				const uint32_t bits_q8 = enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(
				    4, mb_coeffs_bp, coeff_probs_override, lctx, actx, fractional ? &range : NULL);
				cost_bpred_cmp = partial_sse + rate_penalty(lambda_y, bits_q8, fractional) + lambda_y * rate;
				cost_bpred_cmp += (uint32_t)(((uint64_t)lambda_y * bpred_signal_bits_q8) >> 11);
			}

			int choose_i16 = stopped || best_cost_i16 < cost_bpred_cmp;
			if (display && !stopped && best_i16_inited) {
				const uint8_t* input = tuning->score_rgb + ((size_t)y0 * w + x0) * tuning->rgb_channels;
				const unsigned stride = w * tuning->rgb_channels;
				const uint8_t* bp = recon.y + (size_t)y0 * recon.y_stride + x0;
				const uint32_t i16_error = display_error(tuning, input, stride, best_i16_recon_y, 16, uf, vf, 16, 16);
				const uint32_t bp_error = display_error(tuning, input, stride, bp, recon.y_stride, uf, vf, 16, 16);
				choose_i16 = best_cost_i16 - best_i16_sse + i16_error < cost_bpred_cmp - partial_sse + bp_error;
			}
			int16_t* mbdst = out + mb_index * coeffs_per_mb;
			int16_t* ydst = mbdst + 16;
			if (choose_i16) {
				if (tuning && (tuning->ac_trellis & ENC_TRELLIS_I16)) {
					const uint64_t trellis_start = enc_profile_start(sample != NULL);
					pred16x16_build(pred_tmp, best_i16_mode, A16, L16, have_above, have_left, 127, 129, above_left);
					memcpy(y2_deq, best_i16_y2, sizeof(y2_deq));
					dequant4x4_inplace(y2_deq, qf.y2_dc, qf.y2_ac);
					inv_wht4x4(y2_deq, y_dc16);
					trellis_fixed_prediction(best_i16_yblk, 0, y_dc16, yuv->y, yuv->y_stride, w, h,
					                         x0, y0, pred_tmp, 16, qf.y1_dc, qf.y1_ac, lambda_y,
					                         coeff_probs_override, best_i16_recon_y, tuning->ac_trellis & ENC_TRELLIS_FAST);
					ENC_PROFILE_ADD(sample, sample_trellis_ns, trellis_start);
				}
				y_modes[mb_index] = (uint8_t)best_i16_mode;
				for (int i = 0; i < 16; ++i) mbdst[i] = best_i16_y2[i];
				for (int n = 0; n < 16; ++n) {
					for (int i = 0; i < 16; ++i) ydst[(size_t)n * 16u + (size_t)i] = best_i16_yblk[n][i];
					b_modes[mb_index * 16u + (size_t)n] = 0;
				}
				for (uint32_t dy = 0; dy < 16; ++dy) {
					memcpy(recon.y + (size_t)(y0 + dy) * recon.y_stride + (size_t)x0,
					       best_i16_recon_y + dy * 16u,
					       16);
				}
			} else {
				y_modes[mb_index] = 4; // B_PRED
				// Y2 remains 0 for B_PRED; out is zero-initialized.
				for (int n = 0; n < 16; ++n) {
					for (int i = 0; i < 16; ++i) ydst[(size_t)n * 16u + (size_t)i] = cand_y_coeffs[n][i];
					b_modes[mb_index * 16u + (size_t)n] = cand_b_modes[n];
				}
			}

			// Store U/V coeffs after Y.
			int16_t* dst = out + mb_index * coeffs_per_mb + 16 + (16 * 16);
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = best_ublk[n][i];
				dst += 16;
			}
			for (int n = 0; n < 4; ++n) {
				for (int i = 0; i < 16; ++i) dst[i] = best_vblk[n][i];
				dst += 16;
			}

			if (tracing && (!tuning->trace_skip || enc_vp8_mb_has_coeffs(mbdst)))
				(void)enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(
				    y_modes[mb_index], mbdst, coeff_probs_override, &left, &top[mbx], &ranges[partition]);
			if (contexts || tracing) enc_vp8_commit_edges(&left, &top[mbx], mbdst, choose_i16);
			if (sample && sample->sampled_edges) {
				uint8_t* saved = sample->sampled_edges + (mb_index >> 7) * 32;
				const uint8_t* y = recon.y + (size_t)y0 * recon.y_stride + x0;
				uint8_t edges[32];
				memcpy(edges, y + 15u * recon.y_stride, 16);
				for (unsigned j = 0; j < 16; j++) edges[16 + j] = y[j * recon.y_stride + 15];
				if (coeff_probs_override) sample->changed_boundaries += memcmp(saved, edges, 32) != 0;
				else memcpy(saved, edges, 32);
			}

		}
	}

	if (auto_filter_out) {
		const uint64_t filter_start = enc_profile_start(profile != NULL);
		const EncYuv420Image reconstructed = {w, h, recon.y_stride, recon.uv_stride, recon.y, recon.u, recon.v};
		enc_vp8_loopfilter_auto((uint8_t)qindex, yuv, &reconstructed, y_modes, out, coeffs_per_mb,
		                        tuning ? tuning->filter_policy : 0, auto_filter_out);
		ENC_PROFILE_ADD(profile, filter_ns, filter_start);
	}
	enc_vp8_recon_free(&recon);
	*y_modes_out = y_modes;
	*y_modes_count_out = (size_t)mb_total;
	*b_modes_out = b_modes;
	*b_modes_count_out = (size_t)mb_total * 16u;
	*uv_modes_out = uv_modes;
	*uv_modes_count_out = (size_t)mb_total;
	*coeffs_out = out;
	*coeffs_count_out = coeffs_total;
	return 0;
}
