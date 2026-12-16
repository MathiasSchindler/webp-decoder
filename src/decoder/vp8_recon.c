#include "vp8_recon.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)) && \
    !defined(VP8_DISABLE_X86_SIMD)
#include <emmintrin.h>
#define VP8_RECON_SSE2 1
#endif

#include "vp8_loopfilter.h"
#include "../vp8/vp8_pred.h"
#include "../vp8/vp8_quant.h"
#include "../vp8/vp8_transform.h"

// --- Helpers ---

static inline uint8_t clamp255_i32(int32_t v) {
	if (v < 0) return 0;
	if (v > 255) return 255;
	return (uint8_t)v;
}

#if VP8_RECON_SSE2
static inline uint32_t load_u32le(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void store_u32le(uint8_t* p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}
#endif

static inline int dc_q(int q) { return vp8_dc_q(q); }
static inline int ac_q(int q) { return vp8_ac_q(q); }

static void fill_block(uint8_t* dst, uint32_t stride, uint32_t n, uint8_t v) {
#if VP8_RECON_SSE2
	if (n == 16) {
		const __m128i vv = _mm_set1_epi8((char)v);
		for (uint32_t r = 0; r < 16; r++) _mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), vv);
		return;
	}
	if (n == 8) {
		const __m128i vv = _mm_set1_epi8((char)v);
		for (uint32_t r = 0; r < 8; r++) _mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), vv);
		return;
	}
#endif
	for (uint32_t r = 0; r < n; r++) memset(dst + (size_t)r * stride, v, n);
}

typedef enum {
	TOKEN_BLOCK_Y1 = 0,
	TOKEN_BLOCK_UV = 1,
	TOKEN_BLOCK_Y2 = 2,
} TokenBlock;

typedef struct {
	int quant_idx;
	int factor[3][2];
} DequantFactors;

static void dequant_init(DequantFactors* dqf, const Vp8DecodedFrame* decoded) {
	// Mirrors RFC 6386 reference dequant_init().
	int seg_count = decoded->segmentation_enabled ? 4 : 1;
	for (int i = 0; i < seg_count; i++) {
		int q = (int)decoded->q_index;
		if (decoded->segmentation_enabled) {
			q = decoded->segmentation_abs ? decoded->seg_quant_idx[i] : (q + decoded->seg_quant_idx[i]);
		}
		dqf[i].quant_idx = q;

		dqf[i].factor[TOKEN_BLOCK_Y1][0] = dc_q(q + decoded->y1_dc_delta_q);
		dqf[i].factor[TOKEN_BLOCK_Y1][1] = ac_q(q);
		dqf[i].factor[TOKEN_BLOCK_UV][0] = dc_q(q + decoded->uv_dc_delta_q);
		dqf[i].factor[TOKEN_BLOCK_UV][1] = ac_q(q + decoded->uv_ac_delta_q);
		dqf[i].factor[TOKEN_BLOCK_Y2][0] = dc_q(q + decoded->y2_dc_delta_q) * 2;
		dqf[i].factor[TOKEN_BLOCK_Y2][1] = ac_q(q + decoded->y2_ac_delta_q) * 155 / 100;
		if (dqf[i].factor[TOKEN_BLOCK_Y2][1] < 8) dqf[i].factor[TOKEN_BLOCK_Y2][1] = 8;
		if (dqf[i].factor[TOKEN_BLOCK_UV][0] > 132) dqf[i].factor[TOKEN_BLOCK_UV][0] = 132;
	}
}

// --- Inverse transforms from RFC 6386 ---

static void inv_wht4x4(const int16_t* in, int16_t* out) { vp8_inv_wht4x4(in, out); }

static void inv_dct4x4(const int16_t* input, int16_t* output) { vp8_inv_dct4x4(input, output); }

static void inv_wht4x4_dc_only(int16_t dc, int16_t* out) { vp8_inv_wht4x4_dc_only(dc, out); }

static int inv_dct4x4_dc_value(int16_t dc) { return ((int)dc + 4) >> 3; }

typedef enum {
	COEFFS_ZERO = 0,
	COEFFS_DC_ONLY = 1,
	COEFFS_HAS_AC = 2,
} CoeffClass;

static inline int coeffs_have_nonzero_ac(const int16_t* coeffs) {
#if VP8_RECON_SSE2
	const __m128i zero = _mm_setzero_si128();
	__m128i a = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 1));
	__m128i b = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	__m128i z = _mm_cmpeq_epi16(_mm_or_si128(a, b), zero);
	return _mm_movemask_epi8(z) != 0xffff;
#else
	for (int i = 1; i < 16; i++) {
		if (coeffs[i] != 0) return 1;
	}
	return 0;
#endif
}

static inline CoeffClass coeffs_classify(const int16_t* coeffs) {
	return coeffs_have_nonzero_ac(coeffs) ? COEFFS_HAS_AC : (coeffs[0] == 0 ? COEFFS_ZERO : COEFFS_DC_ONLY);
}

#if VP8_RECON_SSE2
static void dequant_block4_sse2(const int16_t* coeffs, int dc_factor, int ac_factor, int16_t out[16]) {
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = (int16_t)(coeffs[0] * dc_factor);
}

static void dequant_block4_with_dc_sse2(int16_t dc, const int16_t* coeffs, int ac_factor, int16_t out[16]) {
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = dc;
}
#endif

static void add_block4_constant(uint8_t* dst, uint32_t stride, int delta) {
#if VP8_RECON_SSE2
	const __m128i zero = _mm_setzero_si128();
	const __m128i d = _mm_set1_epi16((int16_t)delta);
	for (uint32_t rr = 0; rr < 4; rr++) {
		uint8_t* row = dst + (size_t)rr * stride;
		__m128i p = _mm_cvtsi32_si128((int)load_u32le(row));
		p = _mm_unpacklo_epi8(p, zero);
		p = _mm_adds_epi16(p, d);
		p = _mm_packus_epi16(p, zero);
		store_u32le(row, (uint32_t)_mm_cvtsi128_si32(p));
	}
	return;
#endif
	for (uint32_t rr = 0; rr < 4; rr++) {
		for (uint32_t cc = 0; cc < 4; cc++) {
			uint8_t* p = dst + (size_t)rr * stride + cc;
			*p = clamp255_i32((int32_t)*p + delta);
		}
	}
}

static void add_block4_residue(uint8_t* dst, uint32_t stride, const int16_t res[16]) {
#if VP8_RECON_SSE2
	const __m128i zero = _mm_setzero_si128();
	for (uint32_t rr = 0; rr < 4; rr++) {
		uint8_t* row = dst + (size_t)rr * stride;
		__m128i p = _mm_cvtsi32_si128((int)load_u32le(row));
		__m128i r = _mm_loadl_epi64((const __m128i*)(const void*)(res + (size_t)rr * 4u));
		p = _mm_unpacklo_epi8(p, zero);
		p = _mm_adds_epi16(p, r);
		p = _mm_packus_epi16(p, zero);
		store_u32le(row, (uint32_t)_mm_cvtsi128_si32(p));
	}
	return;
#endif
	for (uint32_t rr = 0; rr < 4; rr++) {
		for (uint32_t cc = 0; cc < 4; cc++) {
			uint8_t* p = dst + (size_t)rr * stride + cc;
			*p = clamp255_i32((int32_t)*p + (int32_t)res[rr * 4u + cc]);
		}
	}
}

static void reconstruct_block4(uint8_t* dst, uint32_t stride, const int16_t* coeffs,
                               int dc_factor, int ac_factor, Vp8ReconProfile* profile,
                               uint32_t plane) {
	CoeffClass cc = coeffs_classify(coeffs);
	if (profile && plane < 4u) profile->block_class[plane][(int)cc]++;
	if (cc == COEFFS_ZERO) return;

	if (cc != COEFFS_HAS_AC) {
		int16_t dc = (int16_t)(coeffs[0] * dc_factor);
		uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
		add_block4_constant(dst, stride, inv_dct4x4_dc_value(dc));
		if (profile) {
			profile->add_constant_ns += os_monotonic_raw_ns() - t0;
			profile->add_constant_calls++;
			profile->idct_ns[COEFFS_DC_ONLY] += os_monotonic_raw_ns() - t0;
		}
		return;
	}

	int16_t cdeq[16];
#if VP8_RECON_SSE2
	dequant_block4_sse2(coeffs, dc_factor, ac_factor, cdeq);
#else
	for (int i = 0; i < 16; i++) {
		int fct = (i == 0) ? dc_factor : ac_factor;
		cdeq[i] = (int16_t)(coeffs[i] * fct);
	}
#endif
	int16_t res[16];
	uint64_t idct_t0 = profile ? os_monotonic_raw_ns() : 0;
	inv_dct4x4(cdeq, res);
	if (profile) profile->idct_ns[COEFFS_HAS_AC] += os_monotonic_raw_ns() - idct_t0;
	uint64_t add_t0 = profile ? os_monotonic_raw_ns() : 0;
	add_block4_residue(dst, stride, res);
	if (profile) {
		profile->add_residue_ns += os_monotonic_raw_ns() - add_t0;
		profile->add_residue_calls++;
	}
}

static void reconstruct_block4_with_dc(uint8_t* dst, uint32_t stride, int16_t dc,
                                       const int16_t* coeffs, int ac_factor, Vp8ReconProfile* profile,
                                       uint32_t plane) {
	CoeffClass cc = coeffs_classify(coeffs);
	CoeffClass effective = (cc == COEFFS_HAS_AC) ? COEFFS_HAS_AC : (dc == 0 ? COEFFS_ZERO : COEFFS_DC_ONLY);
	if (profile && plane < 4u) profile->block_class[plane][(int)effective]++;
	if (cc != COEFFS_HAS_AC) {
		if (dc != 0) {
			uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
			add_block4_constant(dst, stride, inv_dct4x4_dc_value(dc));
			if (profile) {
				profile->add_constant_ns += os_monotonic_raw_ns() - t0;
				profile->add_constant_calls++;
				profile->idct_ns[COEFFS_DC_ONLY] += os_monotonic_raw_ns() - t0;
			}
		}
		return;
	}

	int16_t cdeq[16];
#if VP8_RECON_SSE2
	dequant_block4_with_dc_sse2(dc, coeffs, ac_factor, cdeq);
#else
	cdeq[0] = dc;
	for (int i = 1; i < 16; i++) cdeq[i] = (int16_t)(coeffs[i] * ac_factor);
#endif
	int16_t res[16];
	uint64_t idct_t0 = profile ? os_monotonic_raw_ns() : 0;
	inv_dct4x4(cdeq, res);
	if (profile) profile->idct_ns[COEFFS_HAS_AC] += os_monotonic_raw_ns() - idct_t0;
	uint64_t add_t0 = profile ? os_monotonic_raw_ns() : 0;
	add_block4_residue(dst, stride, res);
	if (profile) {
		profile->add_residue_ns += os_monotonic_raw_ns() - add_t0;
		profile->add_residue_calls++;
	}
}

// --- Prediction ---

static void pred_dc(uint8_t* dst, uint32_t stride, const uint8_t* A, const uint8_t* L, uint32_t n, int have_above,
                    int have_left, uint8_t above_oob, uint8_t left_oob) {
	if (!have_above && !have_left) {
		fill_block(dst, stride, n, 128);
		return;
	}
	int sum = 0;
	int shf = 0;
	if (have_above && have_left) {
		for (uint32_t i = 0; i < n; i++) sum += (int)A[i] + (int)L[i];
		shf = (n == 16) ? 5 : (n == 8) ? 4 : 3;
	} else if (have_left) {
		for (uint32_t i = 0; i < n; i++) sum += (int)L[i];
		shf = (n == 16) ? 4 : (n == 8) ? 3 : 2;
	} else {
		for (uint32_t i = 0; i < n; i++) sum += (int)A[i];
		shf = (n == 16) ? 4 : (n == 8) ? 3 : 2;
	}
	uint8_t v = (uint8_t)((sum + (1 << (shf - 1))) >> shf);
	(void)above_oob;
	(void)left_oob;
	fill_block(dst, stride, n, v);
}

static void pred_v(uint8_t* dst, uint32_t stride, const uint8_t* A, uint32_t n, int have_above, uint8_t above_oob) {
	if (!have_above) {
		fill_block(dst, stride, n, above_oob);
		return;
	}
#if VP8_RECON_SSE2
	if (n == 16) {
		const __m128i row = _mm_loadu_si128((const __m128i*)(const void*)A);
		for (uint32_t r = 0; r < 16; r++) _mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), row);
		return;
	}
	if (n == 8) {
		const __m128i row = _mm_loadl_epi64((const __m128i*)(const void*)A);
		for (uint32_t r = 0; r < 8; r++) _mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), row);
		return;
	}
#endif
	for (uint32_t r = 0; r < n; r++) {
		memcpy(dst + (size_t)r * stride, A, n);
	}
}

static void pred_h(uint8_t* dst, uint32_t stride, const uint8_t* L, uint32_t n, int have_left, uint8_t left_oob) {
	for (uint32_t r = 0; r < n; r++) {
		uint8_t v = have_left ? L[r] : left_oob;
#if VP8_RECON_SSE2
		if (n == 16) {
			_mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), _mm_set1_epi8((char)v));
			continue;
		}
		if (n == 8) {
			_mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), _mm_set1_epi8((char)v));
			continue;
		}
#endif
		memset(dst + (size_t)r * stride, v, n);
	}
}

static void pred_tm(uint8_t* dst, uint32_t stride, const uint8_t* A, const uint8_t* L, uint32_t n, int have_above,
                    int have_left, uint8_t above_oob, uint8_t left_oob) {
	uint8_t P = 128;
	if (have_above && have_left) {
		P = A[-1];
	} else if (!have_above && have_left) {
		P = above_oob; // A[-1]
	} else if (have_above && !have_left) {
		P = left_oob; // L[-1]
	} else {
		// For TM_PRED, use the out-of-bounds value for the pixel above-left.
		// RFC 6386 Section 12: pixels above the top row (including above-left) are 127.
		P = above_oob;
	}
#if VP8_RECON_SSE2
	if (n == 16) {
		const __m128i zero = _mm_setzero_si128();
		const __m128i p = _mm_set1_epi16((short)P);
		const __m128i a = have_above ? _mm_loadu_si128((const __m128i*)(const void*)A) : _mm_set1_epi8((char)above_oob);
		const __m128i a_lo = _mm_unpacklo_epi8(a, zero);
		const __m128i a_hi = _mm_unpackhi_epi8(a, zero);
		for (uint32_t r = 0; r < 16; r++) {
			uint8_t Lv = have_left ? L[r] : left_oob;
			const __m128i l = _mm_set1_epi16((short)Lv);
			const __m128i out_lo = _mm_add_epi16(_mm_sub_epi16(a_lo, p), l);
			const __m128i out_hi = _mm_add_epi16(_mm_sub_epi16(a_hi, p), l);
			_mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), _mm_packus_epi16(out_lo, out_hi));
		}
		return;
	}
	if (n == 8) {
		const __m128i zero = _mm_setzero_si128();
		const __m128i p = _mm_set1_epi16((short)P);
		const __m128i a = have_above ? _mm_loadl_epi64((const __m128i*)(const void*)A) : _mm_set1_epi8((char)above_oob);
		const __m128i a_lo = _mm_unpacklo_epi8(a, zero);
		for (uint32_t r = 0; r < 8; r++) {
			uint8_t Lv = have_left ? L[r] : left_oob;
			const __m128i out = _mm_add_epi16(_mm_sub_epi16(a_lo, p), _mm_set1_epi16((short)Lv));
			_mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), _mm_packus_epi16(out, zero));
		}
		return;
	}
#endif
	for (uint32_t r = 0; r < n; r++) {
		uint8_t Lv = have_left ? L[r] : left_oob;
		for (uint32_t c = 0; c < n; c++) {
			uint8_t Av = have_above ? A[c] : above_oob;
			dst[r * stride + c] = clamp255_i32((int32_t)Lv + (int32_t)Av - (int32_t)P);
		}
	}
}

static int checked_mul_size(size_t a, size_t b, size_t* out) {
	if (!out) return -1;
	if (a != 0 && b > SIZE_MAX / a) return -1;
	*out = a * b;
	return 0;
}

static int checked_add_size(size_t a, size_t b, size_t* out) {
	if (!out) return -1;
	if (a > SIZE_MAX - b) return -1;
	*out = a + b;
	return 0;
}

static int yuv420_alloc_internal(Yuv420Image* img, uint32_t width, uint32_t height, int initialize) {
	if (!img || width == 0 || height == 0) {
		errno = EINVAL;
		return -1;
	}
	*img = (Yuv420Image){0};
	img->width = width;
	img->height = height;
	img->stride_y = width;
	img->stride_uv = width / 2u + (width & 1u);

	size_t ysz = 0;
	size_t uvsz = 0;
	size_t uv_total = 0;
	size_t total = 0;
	size_t uvh = (size_t)(height / 2u + (height & 1u));
	if (checked_mul_size((size_t)img->stride_y, (size_t)height, &ysz) != 0 ||
	    checked_mul_size((size_t)img->stride_uv, uvh, &uvsz) != 0 ||
	    checked_mul_size(uvsz, 2u, &uv_total) != 0 ||
	    checked_add_size(ysz, uv_total, &total) != 0) {
		*img = (Yuv420Image){0};
		errno = ENOMEM;
		return -1;
	}

	uint8_t* base = (uint8_t*)malloc(total);
	if (!base) {
		*img = (Yuv420Image){0};
		errno = ENOMEM;
		return -1;
	}
	img->y = base;
	img->u = base + ysz;
	img->v = img->u + uvsz;
	if (initialize) {
		memset(img->y, 0, ysz);
		memset(img->u, 128, uvsz);
		memset(img->v, 128, uvsz);
	}
	return 0;
}

int yuv420_alloc(Yuv420Image* img, uint32_t width, uint32_t height) {
	return yuv420_alloc_internal(img, width, height, 1);
}

void yuv420_free(Yuv420Image* img) {
	if (!img) return;
	free(img->y);
	*img = (Yuv420Image){0};
}

static void get_above_row(const uint8_t* plane, uint32_t stride, uint32_t width, uint32_t x, uint32_t y, uint32_t n,
                          uint8_t fill, uint8_t* out) {
	(void)width;
	if (y == 0) {
		for (uint32_t i = 0; i < n; i++) out[i] = fill;
		return;
	}
	const uint8_t* src = plane + (size_t)(y - 1u) * stride + x;
	for (uint32_t i = 0; i < n; i++) out[i] = src[i];
}

static void get_left_col(const uint8_t* plane, uint32_t stride, uint32_t height, uint32_t x, uint32_t y, uint32_t n,
                         uint8_t fill, uint8_t* out) {
	(void)height;
	if (x == 0) {
		for (uint32_t i = 0; i < n; i++) out[i] = fill;
		return;
	}
	uint32_t col = x - 1;
	for (uint32_t i = 0; i < n; i++) {
		out[i] = plane[(y + i) * stride + col];
	}
}

typedef struct {
	const int16_t* y2;
	const int16_t* y;
	const int16_t* u;
	const int16_t* v;
} ReconCoeffView;

static void reconstruct_macroblock_keyframe(Yuv420Image* pad, const Vp8DecodedFrame* decoded, const DequantFactors dqf[4],
                                            uint32_t mb, const Vp8MacroblockSyntax* syntax,
                                            const ReconCoeffView* coeffs, Vp8ReconProfile* profile) {
	uint32_t mb_cols = decoded->mb_cols;
	uint32_t mb_r = mb / mb_cols;
	uint32_t mb_c = mb - mb_r * mb_cols;
	uint32_t seg = decoded->segmentation_enabled ? (uint32_t)(syntax->segment_id & 3u) : 0u;
	const DequantFactors* q = &dqf[seg];

	uint32_t x = mb_c * 16u;
	uint32_t y = mb_r * 16u;

	uint8_t ymode = syntax->ymode;
	if (ymode == 4) {
		for (uint32_t sb_r = 0; sb_r < 4; sb_r++) {
			for (uint32_t sb_c = 0; sb_c < 4; sb_c++) {
				uint32_t sb = sb_r * 4u + sb_c;
				uint8_t mode = syntax->bmode ? syntax->bmode[sb] : 0;
				uint32_t sx = x + sb_c * 4u;
				uint32_t sy = y + sb_r * 4u;

				uint8_t A8[9];
				const uint8_t* A = NULL;
				uint8_t L4[4];
				if (sy != 0 && sx != 0 && sx + 7u < pad->width && (sb_c != 3 || sb_r == 0)) {
					A = pad->y + (size_t)(sy - 1u) * pad->stride_y + sx;
				} else {
					if (sy == 0) A8[0] = 127;
					else if (sx == 0) A8[0] = 129;
					else A8[0] = pad->y[(sy - 1) * pad->stride_y + (sx - 1)];

					for (uint32_t i = 0; i < 8; i++) {
						if (sy == 0) {
							A8[1 + i] = 127;
							continue;
						}
						uint32_t row = sy - 1;
						uint32_t col;
						if (sb_c == 3 && i >= 4) {
							if (y == 0) {
								A8[1 + i] = 127;
								continue;
							}
							row = y - 1;
							col = x + 16u + (i - 4u);
						} else {
							col = sx + i;
						}
						if (col >= pad->width) col = pad->width - 1;
						A8[1 + i] = pad->y[row * pad->stride_y + col];
					}
					A = &A8[1];
				}

				if (sx == 0) {
					for (uint32_t i = 0; i < 4; i++) L4[i] = 129;
				} else {
					for (uint32_t i = 0; i < 4; i++) {
						L4[i] = pad->y[(sy + i) * pad->stride_y + (sx - 1)];
					}
				}

				uint8_t* dst = pad->y + (size_t)sy * pad->stride_y + sx;
				uint64_t pred_t0 = profile ? os_monotonic_raw_ns() : 0;
				vp8_bpred4x4(dst, pad->stride_y, A, L4, mode);
				if (profile && mode < 10u) {
					profile->b_prediction_ns[mode] += os_monotonic_raw_ns() - pred_t0;
					profile->b_prediction_calls[mode]++;
				}
				if (syntax->has_coeff) {
					const int16_t* cq = coeffs->y + (size_t)sb * 16u;
					reconstruct_block4(dst, pad->stride_y, cq, q->factor[TOKEN_BLOCK_Y1][0],
					                   q->factor[TOKEN_BLOCK_Y1][1], profile, 0);
				}
			}
		}
	} else {
		uint8_t* pred_y_dst = pad->y + (size_t)y * pad->stride_y + x;
		uint32_t pred_y_stride = pad->stride_y;
		uint8_t A16[20];
		uint8_t L16[16];
		get_above_row(pad->y, pad->stride_y, pad->width, x, y, 16, 127, A16);
		get_left_col(pad->y, pad->stride_y, pad->height, x, y, 16, 129, L16);
		A16[16] = A16[15];
		A16[17] = A16[15];
		A16[18] = A16[15];
		A16[19] = A16[15];
		int have_above = (y != 0);
		int have_left = (x != 0);

		uint64_t pred_t0 = profile ? os_monotonic_raw_ns() : 0;
		switch (ymode) {
			case 0: pred_dc(pred_y_dst, pred_y_stride, A16, L16, 16, have_above, have_left, 127, 129); break;
			case 1: pred_v(pred_y_dst, pred_y_stride, A16, 16, have_above, 127); break;
			case 2: pred_h(pred_y_dst, pred_y_stride, L16, 16, have_left, 129); break;
			case 3: {
				uint8_t Ap[17];
				Ap[0] = have_above && have_left ? pad->y[(y - 1) * pad->stride_y + (x - 1)] : (have_above ? 129 : 127);
				for (uint32_t i = 0; i < 16; i++) Ap[1 + i] = A16[i];
				pred_tm(pred_y_dst, pred_y_stride, &Ap[1], L16, 16, have_above, have_left, 127, 129);
				break;
			}
			default: pred_dc(pred_y_dst, pred_y_stride, A16, L16, 16, have_above, have_left, 127, 129); break;
		}
		if (profile) {
			uint32_t idx = (ymode < 5u) ? ymode : 0u;
			profile->y_prediction_ns[idx] += os_monotonic_raw_ns() - pred_t0;
			profile->y_prediction_calls[idx]++;
		}

		if (syntax->has_coeff) {
			int16_t y2_dc[16];
			const int16_t* y2q = coeffs->y2;
			CoeffClass y2_class = coeffs_classify(y2q);
			if (profile) profile->block_class[1][(int)y2_class]++;
			uint64_t y2_t0 = profile ? os_monotonic_raw_ns() : 0;
			if (y2_class == COEFFS_ZERO) {
				memset(y2_dc, 0, sizeof(y2_dc));
			} else if (y2_class != COEFFS_HAS_AC) {
				int16_t dc = (int16_t)(y2q[0] * q->factor[TOKEN_BLOCK_Y2][0]);
				inv_wht4x4_dc_only(dc, y2_dc);
			} else {
				int16_t y2_deq[16];
#if VP8_RECON_SSE2
				dequant_block4_sse2(y2q, q->factor[TOKEN_BLOCK_Y2][0], q->factor[TOKEN_BLOCK_Y2][1], y2_deq);
#else
				for (int i = 0; i < 16; i++) {
					int fct = (i == 0) ? q->factor[TOKEN_BLOCK_Y2][0] : q->factor[TOKEN_BLOCK_Y2][1];
					y2_deq[i] = (int16_t)(y2q[i] * fct);
				}
#endif
				inv_wht4x4(y2_deq, y2_dc);
			}
			if (profile) profile->y2_wht_ns[(int)y2_class] += os_monotonic_raw_ns() - y2_t0;

			for (uint32_t sb_r = 0; sb_r < 4; sb_r++) {
				for (uint32_t sb_c = 0; sb_c < 4; sb_c++) {
					uint32_t sb = sb_r * 4u + sb_c;
					const int16_t* cq = coeffs->y + (size_t)sb * 16u;
					uint32_t bx = sb_c * 4u;
					uint32_t by = sb_r * 4u;
					uint8_t* dst = pred_y_dst + (size_t)by * pred_y_stride + bx;
					reconstruct_block4_with_dc(dst, pred_y_stride, y2_dc[sb], cq,
					                           q->factor[TOKEN_BLOCK_Y1][1], profile, 0);
				}
			}
		}
	}

	uint32_t cx = mb_c * 8u;
	uint32_t cy = mb_r * 8u;
	uint32_t cw = (pad->width + 1u) / 2u;
	uint32_t ch = (pad->height + 1u) / 2u;

	uint8_t* pred_u_dst = pad->u + (size_t)cy * pad->stride_uv + cx;
	uint8_t* pred_v_dst = pad->v + (size_t)cy * pad->stride_uv + cx;
	uint32_t pred_uv_stride = pad->stride_uv;
	uint8_t A8u[8];
	uint8_t L8u[8];
	uint8_t A8v[8];
	uint8_t L8v[8];
	get_above_row(pad->u, pad->stride_uv, cw, cx, cy, 8, 127, A8u);
	get_left_col(pad->u, pad->stride_uv, ch, cx, cy, 8, 129, L8u);
	get_above_row(pad->v, pad->stride_uv, cw, cx, cy, 8, 127, A8v);
	get_left_col(pad->v, pad->stride_uv, ch, cx, cy, 8, 129, L8v);
	int have_above_c = (cy != 0);
	int have_left_c = (cx != 0);
	uint64_t uv_pred_t0 = profile ? os_monotonic_raw_ns() : 0;
	switch (syntax->uv_mode) {
		case 0:
			pred_dc(pred_u_dst, pred_uv_stride, A8u, L8u, 8, have_above_c, have_left_c, 127, 129);
			pred_dc(pred_v_dst, pred_uv_stride, A8v, L8v, 8, have_above_c, have_left_c, 127, 129);
			break;
		case 1:
			pred_v(pred_u_dst, pred_uv_stride, A8u, 8, have_above_c, 127);
			pred_v(pred_v_dst, pred_uv_stride, A8v, 8, have_above_c, 127);
			break;
		case 2:
			pred_h(pred_u_dst, pred_uv_stride, L8u, 8, have_left_c, 129);
			pred_h(pred_v_dst, pred_uv_stride, L8v, 8, have_left_c, 129);
			break;
		case 3: {
			uint8_t Apu[9];
			uint8_t Apv[9];
			Apu[0] = have_above_c && have_left_c ? pad->u[(cy - 1) * pad->stride_uv + (cx - 1)] : (have_above_c ? 129 : 127);
			Apv[0] = have_above_c && have_left_c ? pad->v[(cy - 1) * pad->stride_uv + (cx - 1)] : (have_above_c ? 129 : 127);
			for (uint32_t i = 0; i < 8; i++) {
				Apu[1 + i] = A8u[i];
				Apv[1 + i] = A8v[i];
			}
			pred_tm(pred_u_dst, pred_uv_stride, &Apu[1], L8u, 8, have_above_c, have_left_c, 127, 129);
			pred_tm(pred_v_dst, pred_uv_stride, &Apv[1], L8v, 8, have_above_c, have_left_c, 127, 129);
			break;
		}
		default:
			pred_dc(pred_u_dst, pred_uv_stride, A8u, L8u, 8, have_above_c, have_left_c, 127, 129);
			pred_dc(pred_v_dst, pred_uv_stride, A8v, L8v, 8, have_above_c, have_left_c, 127, 129);
			break;
	}
	if (profile) {
		uint32_t idx = (syntax->uv_mode < 4u) ? syntax->uv_mode : 0u;
		profile->uv_prediction_ns[idx] += os_monotonic_raw_ns() - uv_pred_t0;
		profile->uv_prediction_calls[idx]++;
	}

	if (!syntax->has_coeff) return;

	for (uint32_t b = 0; b < 4; b++) {
		uint32_t br = b / 2u;
		uint32_t bc = b % 2u;
		const int16_t* cuq = coeffs->u + (size_t)b * 16u;
		const int16_t* cvq = coeffs->v + (size_t)b * 16u;
		uint32_t bx = bc * 4u;
		uint32_t by = br * 4u;
		uint8_t* dst_u = pred_u_dst + (size_t)by * pred_uv_stride + bx;
		uint8_t* dst_v = pred_v_dst + (size_t)by * pred_uv_stride + bx;
		reconstruct_block4(dst_u, pred_uv_stride, cuq, q->factor[TOKEN_BLOCK_UV][0],
		                   q->factor[TOKEN_BLOCK_UV][1], profile, 2);
		reconstruct_block4(dst_v, pred_uv_stride, cvq, q->factor[TOKEN_BLOCK_UV][0],
		                   q->factor[TOKEN_BLOCK_UV][1], profile, 3);
	}
}

static int finish_keyframe_yuv(const Vp8KeyFrameHeader* kf, const Vp8DecodedFrame* decoded, Yuv420Image* pad,
                               Yuv420Image* out, int apply_loopfilter, int keep_padding,
                               Vp8LoopfilterProfile* loopfilter_profile) {
	if (apply_loopfilter) {
		int rc = loopfilter_profile ? vp8_loopfilter_apply_keyframe_profiled(pad, decoded, loopfilter_profile) :
		                              vp8_loopfilter_apply_keyframe(pad, decoded);
		if (rc != 0) {
			yuv420_free(pad);
			return -1;
		}
	}

	if (keep_padding || (pad->width == kf->width && pad->height == kf->height)) {
		*out = *pad;
		out->width = kf->width;
		out->height = kf->height;
		*pad = (Yuv420Image){0};
		return 0;
	}

	Yuv420Image cropped;
	if (yuv420_alloc_internal(&cropped, kf->width, kf->height, 0) != 0) {
		yuv420_free(pad);
		return -1;
	}
	for (uint32_t yy = 0; yy < cropped.height; yy++) {
		memcpy(&cropped.y[yy * cropped.stride_y], &pad->y[yy * pad->stride_y], cropped.width);
	}
	uint32_t cw_out = (cropped.width + 1u) / 2u;
	uint32_t ch_out = (cropped.height + 1u) / 2u;
	for (uint32_t yy = 0; yy < ch_out; yy++) {
		memcpy(&cropped.u[yy * cropped.stride_uv], &pad->u[yy * pad->stride_uv], cw_out);
		memcpy(&cropped.v[yy * cropped.stride_uv], &pad->v[yy * pad->stride_uv], cw_out);
	}

	yuv420_free(pad);
	*out = cropped;
	return 0;
}

static int vp8_reconstruct_keyframe_yuv_internal(const Vp8KeyFrameHeader* kf, const Vp8DecodedFrame* decoded, Yuv420Image* out,
								  int apply_loopfilter, Vp8ReconProfile* recon_profile,
								  Vp8LoopfilterProfile* loopfilter_profile) {
	if (!kf || !decoded || !out) {
		errno = EINVAL;
		return -1;
	}

	if (!decoded->coeff_y2 || !decoded->coeff_y || !decoded->coeff_u || !decoded->coeff_v) {
		errno = EINVAL;
		return -1;
	}

	// Reconstruct into a macroblock-aligned padded buffer first.
	// This matches reference decoders that reconstruct full macroblocks even when the
	// visible frame dimensions are not multiples of 16 (or chroma not multiples of 8).
	uint32_t padded_w = decoded->mb_cols * 16u;
	uint32_t padded_h = decoded->mb_rows * 16u;
	Yuv420Image pad;
	if (yuv420_alloc_internal(&pad, padded_w, padded_h, 0) != 0) return -1;

	DequantFactors dqf[4];
	memset(dqf, 0, sizeof(dqf));
	dequant_init(dqf, decoded);

	uint32_t mb_cols = decoded->mb_cols;
	uint32_t mb_rows = decoded->mb_rows;
	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			uint32_t mb = mb_r * mb_cols + mb_c;
			ReconCoeffView coeffs = {
				.y2 = decoded->coeff_y2 + (size_t)mb * 16u,
				.y = decoded->coeff_y + (size_t)mb * 16u * 16u,
				.u = decoded->coeff_u + (size_t)mb * 4u * 16u,
				.v = decoded->coeff_v + (size_t)mb * 4u * 16u,
			};
			Vp8MacroblockSyntax syntax = {
				.segment_id = decoded->segment_id ? decoded->segment_id[mb] : 0,
				.has_coeff = decoded->has_coeff ? decoded->has_coeff[mb] : 1,
				.has_y2 = (uint8_t)(decoded->ymode[mb] != 4),
				.ymode = decoded->ymode[mb],
				.uv_mode = decoded->uv_mode[mb],
				.bmode = decoded->bmode ? (decoded->bmode + (size_t)mb * 16u) : NULL,
			};
			reconstruct_macroblock_keyframe(&pad, decoded, dqf, mb, &syntax, &coeffs, recon_profile);
		}
	}

	return finish_keyframe_yuv(kf, decoded, &pad, out, apply_loopfilter, 0, loopfilter_profile);
}

static void recon_profile_zero(Vp8ReconProfile* profile) {
	if (!profile) return;
	volatile uint64_t* p = (volatile uint64_t*)(void*)profile;
	for (size_t i = 0; i < sizeof(*profile) / sizeof(uint64_t); i++) p[i] = 0;
}

typedef struct {
	Vp8DecodedFrame* decoded;
	Yuv420Image pad;
	DequantFactors dqf[4];
	int initialized;
	int apply_loopfilter;
} FusedReconState;

static uint8_t* alloc_mb_flags(uint32_t mb_total) {
	size_t bytes = 0;
	if (checked_mul_size((size_t)mb_total, sizeof(uint8_t), &bytes) != 0) {
		errno = ENOMEM;
		return NULL;
	}
	uint8_t* p = (uint8_t*)calloc(1, bytes);
	if (!p) errno = ENOMEM;
	return p;
}

static void reconstruct_visited_mb(Yuv420Image* pad, const Vp8DecodedFrame* decoded, const DequantFactors dqf[4],
                                    uint32_t mb_index, const Vp8MacroblockSyntax* syntax,
                                    const Vp8MacroblockCoeffs* coeffs) {
	const ReconCoeffView view = {
		.y2 = coeffs->y2,
		.y = &coeffs->y[0][0],
		.u = &coeffs->u[0][0],
		.v = &coeffs->v[0][0],
	};
	reconstruct_macroblock_keyframe(pad, decoded, dqf, mb_index, syntax, &view, NULL);
}

static int fused_recon_visit(void* user, uint32_t mb_index, const Vp8MacroblockSyntax* syntax,
                             const Vp8MacroblockCoeffs* coeffs) {
	FusedReconState* state = (FusedReconState*)user;
	if (!state->initialized) {
		uint32_t padded_w = state->decoded->mb_cols * 16u;
		uint32_t padded_h = state->decoded->mb_rows * 16u;
		if (yuv420_alloc_internal(&state->pad, padded_w, padded_h, 0) != 0) return -1;
		memset(state->dqf, 0, sizeof(state->dqf));
		dequant_init(state->dqf, state->decoded);
		if (state->apply_loopfilter) {
			uint32_t mb_total = state->decoded->mb_total;
			if (state->decoded->segmentation_enabled) {
				state->decoded->segment_id = alloc_mb_flags(mb_total);
				if (!state->decoded->segment_id) return -1;
			}
			state->decoded->has_coeff = alloc_mb_flags(mb_total);
			state->decoded->ymode = alloc_mb_flags(mb_total);
			if (!state->decoded->has_coeff || !state->decoded->ymode) return -1;
		}
		state->initialized = 1;
	}
	if (state->apply_loopfilter) {
		if (state->decoded->segment_id) state->decoded->segment_id[mb_index] = syntax->segment_id;
		state->decoded->has_coeff[mb_index] = syntax->has_coeff;
		state->decoded->ymode[mb_index] = syntax->ymode;
	}

	reconstruct_visited_mb(&state->pad, state->decoded, state->dqf, mb_index, syntax, coeffs);
	return 0;
}

static int vp8_decode_reconstruct_keyframe_yuv_internal(ByteSpan vp8_payload, Yuv420Image* out, int apply_loopfilter) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	Vp8KeyFrameHeader kf;
	if (vp8_parse_keyframe_header(vp8_payload, &kf) != 0 || !kf.is_key_frame) {
		errno = EINVAL;
		return -1;
	}

	Vp8DecodedFrame decoded;
	FusedReconState state;
	memset(&state, 0, sizeof(state));
	state.decoded = &decoded;
	state.apply_loopfilter = apply_loopfilter;
	if (vp8_decode_decoded_frame_visit_macroblocks(vp8_payload, &decoded, fused_recon_visit, &state) != 0) {
		yuv420_free(&state.pad);
		vp8_decoded_frame_free(&decoded);
		return -1;
	}
	if (!state.initialized) {
		vp8_decoded_frame_free(&decoded);
		errno = EINVAL;
		return -1;
	}

	int rc = finish_keyframe_yuv(&kf, &decoded, &state.pad, out, apply_loopfilter, 1, NULL);
	vp8_decoded_frame_free(&decoded);
	return rc;
}

int vp8_reconstruct_keyframe_yuv(const Vp8KeyFrameHeader* kf, const Vp8DecodedFrame* decoded, Yuv420Image* out) {
	return vp8_reconstruct_keyframe_yuv_internal(kf, decoded, out, 0, NULL, NULL);
}

int vp8_reconstruct_keyframe_yuv_filtered(const Vp8KeyFrameHeader* kf, const Vp8DecodedFrame* decoded, Yuv420Image* out) {
	return vp8_reconstruct_keyframe_yuv_internal(kf, decoded, out, 1, NULL, NULL);
}

int vp8_reconstruct_keyframe_yuv_filtered_profiled(const Vp8KeyFrameHeader* kf, const Vp8DecodedFrame* decoded,
                                                   Yuv420Image* out, Vp8ReconProfile* recon_profile,
                                                   Vp8LoopfilterProfile* loopfilter_profile) {
	recon_profile_zero(recon_profile);
	return vp8_reconstruct_keyframe_yuv_internal(kf, decoded, out, 1, recon_profile, loopfilter_profile);
}

int vp8_decode_reconstruct_keyframe_yuv(ByteSpan vp8_payload, Yuv420Image* out) {
	return vp8_decode_reconstruct_keyframe_yuv_internal(vp8_payload, out, 0);
}

int vp8_decode_reconstruct_keyframe_yuv_filtered(ByteSpan vp8_payload, Yuv420Image* out) {
	return vp8_decode_reconstruct_keyframe_yuv_internal(vp8_payload, out, 1);
}

enum { ROLLING_MB_ROWS = 8, ROLLING_KEEP_ROWS = 3 };

typedef struct {
	Vp8DecodedFrame* decoded;
	Vp8DecodedFrame filter;
	Yuv420Image pad;
	DequantFactors dqf[4];
	uint8_t* flags;
	uint32_t first_mb_row;
	Vp8YuvRowsVisitor visitor;
	void* user;
} RollingRecon;

static void advance_rolling_window(RollingRecon* state) {
	const uint32_t drop = ROLLING_MB_ROWS - ROLLING_KEEP_ROWS;
	const size_t luma_row = 16u * state->pad.stride_y;
	const size_t chroma_row = 8u * state->pad.stride_uv;
	const size_t cols = state->filter.mb_cols;
	memmove(state->pad.y, state->pad.y + drop * luma_row, ROLLING_KEEP_ROWS * luma_row);
	memmove(state->pad.u, state->pad.u + drop * chroma_row, ROLLING_KEEP_ROWS * chroma_row);
	memmove(state->pad.v, state->pad.v + drop * chroma_row, ROLLING_KEEP_ROWS * chroma_row);
	if (state->filter.segment_id) {
		memmove(state->filter.segment_id, state->filter.segment_id + drop * cols, ROLLING_KEEP_ROWS * cols);
	}
	memmove(state->filter.has_coeff, state->filter.has_coeff + drop * cols, ROLLING_KEEP_ROWS * cols);
	memmove(state->filter.ymode, state->filter.ymode + drop * cols, ROLLING_KEEP_ROWS * cols);
	state->first_mb_row += drop;
}

static int rolling_recon_visit(void* user, uint32_t mb, const Vp8MacroblockSyntax* syntax,
                               const Vp8MacroblockCoeffs* coeffs) {
	RollingRecon* state = (RollingRecon*)user;
	const uint32_t cols = state->decoded->mb_cols;
	if (mb == 0) {
		state->filter = *state->decoded;
		state->filter.mb_rows = ROLLING_MB_ROWS;
		state->filter.mb_total = cols * ROLLING_MB_ROWS;
		if (yuv420_alloc_internal(&state->pad, cols * 16u, 16u * ROLLING_MB_ROWS, 0) != 0) return -1;
		const size_t mb_slots = state->filter.mb_total;
		state->flags = (uint8_t*)malloc(3u * mb_slots);
		if (!state->flags) return -1;
		state->filter.segment_id = state->filter.segmentation_enabled ? state->flags : NULL;
		state->filter.has_coeff = state->flags + mb_slots;
		state->filter.ymode = state->flags + 2u * mb_slots;
		dequant_init(state->dqf, state->decoded);
	}

	const uint32_t row = mb / cols;
	const uint32_t col = mb - row * cols;
	if (row - state->first_mb_row == ROLLING_MB_ROWS) advance_rolling_window(state);
	const uint32_t local_row = row - state->first_mb_row;
	const uint32_t index = local_row * cols + col;
	if (state->filter.segment_id) state->filter.segment_id[index] = syntax->segment_id;
	state->filter.has_coeff[index] = syntax->has_coeff;
	state->filter.ymode[index] = syntax->ymode;
	reconstruct_visited_mb(&state->pad, &state->filter, state->dqf, index, syntax, coeffs);

	// Prediction still needs this row unfiltered. Filtering the preceding
	// row settles the boundary of the row before it, which can now be emitted.
	if (col + 1u == cols && row != 0) {
		if (vp8_loopfilter_apply_row(&state->pad, &state->filter, local_row - 1u) != 0) return -1;
		if (row > 1u && state->visitor(state->user, &state->pad, state->first_mb_row * 16u, (row - 1u) * 16u) != 0)
			return -1;
	}
	return 0;
}

int vp8_decode_keyframe_filtered_rows(ByteSpan vp8_payload, const Vp8KeyFrameHeader* kf,
                                      Vp8YuvRowsVisitor visitor, void* user) {
	if (!kf || !visitor) {
		errno = EINVAL;
		return -1;
	}
	Vp8DecodedFrame decoded;
	RollingRecon state = {.decoded = &decoded, .visitor = visitor, .user = user};
	int rc = vp8_decode_decoded_frame_visit_macroblocks(vp8_payload, &decoded, rolling_recon_visit, &state);
	if (rc == 0) {
		const uint32_t last_row = decoded.mb_rows - state.first_mb_row - 1u;
		rc = vp8_loopfilter_apply_row(&state.pad, &state.filter, last_row);
		if (rc == 0) rc = visitor(user, &state.pad, state.first_mb_row * 16u, kf->height);
	}
	free(state.flags);
	yuv420_free(&state.pad);
	vp8_decoded_frame_free(&decoded);
	return rc;
}
