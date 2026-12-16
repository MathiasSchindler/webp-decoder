#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)) && \
    !defined(VP8_DISABLE_X86_SIMD)
#include <emmintrin.h>
#define VP8_RECON_SSE2 1
#endif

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

static void dequant_block4(const int16_t* coeffs, int dc_factor, int ac_factor, int16_t out[16]) {
#if VP8_RECON_SSE2
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = (int16_t)(coeffs[0] * dc_factor);
#else
	out[0] = (int16_t)(coeffs[0] * dc_factor);
	for (int i = 1; i < 16; i++) out[i] = (int16_t)(coeffs[i] * ac_factor);
#endif
}

static void dequant_block4_with_dc(int16_t dc, const int16_t* coeffs, int ac_factor, int16_t out[16]) {
#if VP8_RECON_SSE2
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = dc;
#else
	out[0] = dc;
	for (int i = 1; i < 16; i++) out[i] = (int16_t)(coeffs[i] * ac_factor);
#endif
}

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
