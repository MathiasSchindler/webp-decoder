#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)) && \
    !defined(VP8_DISABLE_X86_SIMD)
#include <emmintrin.h>
#define ARCH_VP8_BLOCK 1

static inline uint32_t load_u32le(const uint8_t* p) {
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void store_u32le(uint8_t* p, uint32_t v) {
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static inline int arch_vp8_fill_block(uint8_t* dst, uint32_t stride, uint32_t n, uint8_t v) {
	if (n == 16) {
		const __m128i vv = _mm_set1_epi8((char)v);
		for (uint32_t r = 0; r < 16; r++) _mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), vv);
		return 1;
	}
	if (n == 8) {
		const __m128i vv = _mm_set1_epi8((char)v);
		for (uint32_t r = 0; r < 8; r++) _mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), vv);
		return 1;
	}
	return 0;
}

static inline int arch_vp8_coeffs_have_nonzero_ac(const int16_t* coeffs) {
	const __m128i zero = _mm_setzero_si128();
	__m128i a = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 1));
	__m128i b = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	__m128i z = _mm_cmpeq_epi16(_mm_or_si128(a, b), zero);
	return _mm_movemask_epi8(z) != 0xffff;
}

static inline void arch_vp8_dequant_block4(const int16_t* coeffs, int dc_factor, int ac_factor, int16_t out[16]) {
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = (int16_t)(coeffs[0] * dc_factor);
}

static inline void arch_vp8_dequant_block4_with_dc(int16_t dc, const int16_t* coeffs, int ac_factor, int16_t out[16]) {
	const __m128i ac = _mm_set1_epi16((short)ac_factor);
	const __m128i c0 = _mm_loadu_si128((const __m128i*)(const void*)coeffs);
	const __m128i c1 = _mm_loadu_si128((const __m128i*)(const void*)(coeffs + 8));
	_mm_storeu_si128((__m128i*)(void*)out, _mm_mullo_epi16(c0, ac));
	_mm_storeu_si128((__m128i*)(void*)(out + 8), _mm_mullo_epi16(c1, ac));
	out[0] = dc;
}

static inline void arch_vp8_add_block4_constant(uint8_t* dst, uint32_t stride, int delta) {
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
}

static inline void arch_vp8_add_block4_residue(uint8_t* dst, uint32_t stride, const int16_t res[16]) {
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
}

static inline int arch_vp8_pred_v(uint8_t* dst, uint32_t stride, const uint8_t* A, uint32_t n) {
	if (n == 16) {
		const __m128i row = _mm_loadu_si128((const __m128i*)(const void*)A);
		for (uint32_t r = 0; r < 16; r++) _mm_storeu_si128((__m128i*)(void*)(dst + (size_t)r * stride), row);
		return 1;
	}
	if (n == 8) {
		const __m128i row = _mm_loadl_epi64((const __m128i*)(const void*)A);
		for (uint32_t r = 0; r < 8; r++) _mm_storel_epi64((__m128i*)(void*)(dst + (size_t)r * stride), row);
		return 1;
	}
	return 0;
}

static inline int arch_vp8_pred_tm(uint8_t* dst, uint32_t stride, const uint8_t* A, const uint8_t* L, uint32_t n, int have_above,
                    int have_left, uint8_t above_oob, uint8_t left_oob, uint8_t P) {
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
		return 1;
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
		return 1;
	}
	return 0;
}

static inline void arch_vp8_bpred_tm(uint8_t* dst, uint32_t stride, const uint8_t* A, const uint8_t* L) {
	const __m128i zero = _mm_setzero_si128();
	const __m128i a = _mm_unpacklo_epi8(_mm_cvtsi32_si128((int)load_u32le(A)), zero);
	const __m128i p = _mm_set1_epi16((short)A[-1]);
	for (int r = 0; r < 4; r++) {
		const __m128i out = _mm_add_epi16(_mm_sub_epi16(a, p), _mm_set1_epi16((short)L[r]));
		store_u32le(dst + (uint32_t)r * stride, (uint32_t)_mm_cvtsi128_si32(_mm_packus_epi16(out, zero)));
	}
}

static inline int arch_vp8_fill_pred_row(uint8_t* dst, uint32_t n, uint8_t v) {
	if (n == 16) {
		_mm_storeu_si128((__m128i*)(void*)(dst), _mm_set1_epi8((char)v));
		return 1;
	}
	if (n == 8) {
		_mm_storel_epi64((__m128i*)(void*)(dst), _mm_set1_epi8((char)v));
		return 1;
	}
	return 0;
}
#endif
