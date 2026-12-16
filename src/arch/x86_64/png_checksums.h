#pragma once

#include <stddef.h>
#include <stdint.h>

#if defined(__SSSE3__) && !defined(VP8_DISABLE_X86_SIMD)
#define ARCH_PNG_ADLER16 1
#include <tmmintrin.h>
#endif
#if defined(ARCH_PNG_ADLER16) && defined(__PCLMUL__)
#define ARCH_PNG_CRC_FOLD 1
#include <wmmintrin.h>
#if defined(__AVX2__) && defined(__VPCLMULQDQ__)
#define ARCH_PNG_CRC_TWO_LANES 1
#include <immintrin.h>
#endif
#endif

#if defined(ARCH_PNG_CRC_FOLD)
static inline __m128i reverse_nibbles(void) {
	return _mm_setr_epi8(0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15);
}

static inline __m128i reverse_order(void) {
	return _mm_setr_epi8(15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0);
}

static inline __m128i reverse_bits_128(__m128i v) {
	const __m128i nibble = reverse_nibbles();
	const __m128i mask = _mm_set1_epi8(15);
	const __m128i lo = _mm_shuffle_epi8(nibble, _mm_and_si128(v, mask));
	const __m128i hi = _mm_shuffle_epi8(nibble, _mm_and_si128(_mm_srli_epi16(v, 4), mask));
	const __m128i bytes = _mm_or_si128(_mm_slli_epi16(lo, 4), hi);
	return _mm_shuffle_epi8(bytes, reverse_order());
}

static inline __m128i crc32_fold_128(__m128i state, __m128i next) {
	const __m128i fold = _mm_set_epi64x(0xc5b9cd4c, 0xe8a45605); // k = 192, 128
	return _mm_xor_si128(next, _mm_xor_si128(_mm_clmulepi64_si128(state, fold, 0x11),
	                                        _mm_clmulepi64_si128(state, fold, 0x00)));
}

#if defined(ARCH_PNG_CRC_TWO_LANES)
static inline __m256i reverse_bits_256_lanes(__m256i v) {
	const __m256i nibble = _mm256_broadcastsi128_si256(reverse_nibbles());
	const __m256i mask = _mm256_set1_epi8(15);
	const __m256i lo = _mm256_shuffle_epi8(nibble, _mm256_and_si256(v, mask));
	const __m256i hi = _mm256_shuffle_epi8(nibble, _mm256_and_si256(_mm256_srli_epi16(v, 4), mask));
	const __m256i bytes = _mm256_or_si256(_mm256_slli_epi16(lo, 4), hi);
	return _mm256_shuffle_epi8(bytes, _mm256_broadcastsi128_si256(reverse_order()));
}

static __m128i crc32_fold_pairs(__m128i init, const uint8_t* buf, size_t pairs) {
	const __m256i fold = _mm256_set_epi64x(0x569700e5, 0x75be46b7, 0x569700e5, 0x75be46b7); // k = 320, 256
	__m256i state = _mm256_xor_si256(_mm256_zextsi128_si256(init),
	                                reverse_bits_256_lanes(_mm256_loadu_si256((const __m256i*)buf)));
	for (size_t i = 1; i < pairs; ++i) {
		const __m256i next = reverse_bits_256_lanes(_mm256_loadu_si256((const __m256i*)(buf + 32 * i)));
		state = _mm256_xor_si256(next, _mm256_xor_si256(_mm256_clmulepi64_epi128(state, fold, 0x11),
		                                              _mm256_clmulepi64_epi128(state, fold, 0x00)));
	}
	return crc32_fold_128(_mm256_castsi256_si128(state), _mm256_extracti128_si256(state, 1));
}
#endif

static uint32_t arch_png_crc32_fold_blocks(uint32_t crc, const uint8_t* buf, size_t blocks) {
	// Work MSB-first with P = x^32 + 0x04c11db7. The fold constants are x^k mod P.
	const __m128i init = reverse_bits_128(_mm_cvtsi32_si128((int)crc));
	__m128i state;
	size_t i;
#if defined(ARCH_PNG_CRC_TWO_LANES)
	if (blocks >= 8u) {
		i = blocks & ~(size_t)1;
		state = crc32_fold_pairs(init, buf, i / 2u);
	} else
#endif
	{
		i = 1;
		state = _mm_xor_si128(init, reverse_bits_128(_mm_loadu_si128((const __m128i*)buf)));
	}
	for (; i < blocks; ++i) {
		const __m128i next = reverse_bits_128(_mm_loadu_si128((const __m128i*)(buf + 16 * i)));
		state = crc32_fold_128(state, next);
	}

	// Append the CRC's 32 zero bits and fold the result down to 64 bits.
	const __m128i append = _mm_set_epi64x(0xf200aa66, 0x100000000); // k = 96, 32
	state = _mm_xor_si128(_mm_clmulepi64_si128(state, append, 0x11),
	                     _mm_clmulepi64_si128(state, append, 0x00));
	state = _mm_xor_si128(_mm_unpacklo_epi64(state, _mm_setzero_si128()),
	                     _mm_clmulepi64_si128(state, _mm_cvtsi32_si128(0x490d678d), 0x01)); // k = 64

	// Polynomial Barrett reduction: multiply the upper word by floor(x^64/P).
	const __m128i barrett = _mm_set_epi64x(0x104c11db7, 0x104d101df);
	const __m128i quotient = _mm_srli_epi64(_mm_clmulepi64_si128(_mm_srli_epi64(state, 32), barrett, 0x00), 32);
	const __m128i remainder = _mm_xor_si128(state, _mm_clmulepi64_si128(quotient, barrett, 0x10));
	const __m128i reflected = reverse_bits_128(_mm_cvtsi32_si128(_mm_cvtsi128_si32(remainder)));
	return (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(reflected, 12));
}
#endif

#if defined(ARCH_PNG_ADLER16)
static inline void arch_png_adler16(const uint8_t* buf, uint32_t* a, uint32_t* b) {
	const __m128i pixels = _mm_loadu_si128((const __m128i*)buf);
	const __m128i weights = _mm_setr_epi8(16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1);
	const __m128i sum = _mm_sad_epu8(pixels, _mm_setzero_si128());
	__m128i weighted = _mm_madd_epi16(_mm_maddubs_epi16(pixels, weights), _mm_set1_epi16(1));
	weighted = _mm_add_epi32(weighted, _mm_srli_si128(weighted, 8));
	weighted = _mm_add_epi32(weighted, _mm_srli_si128(weighted, 4));
	// Each byte contributes to its own prefix sum and every following one.
	*b += 16u * *a + (uint32_t)_mm_cvtsi128_si32(weighted);
	*a += (uint32_t)_mm_cvtsi128_si32(sum) + (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(sum, 8));
}
#endif
