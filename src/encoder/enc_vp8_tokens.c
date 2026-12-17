#include "enc_vp8_tokens.h"

#include "enc_bool.h"
#include "enc_pad.h"
#include "../vp8/vp8_partitions.h"
#ifdef WEBP_HAVE_PARALLEL_TOKENS
#include "../platform/parallel.h"
#endif

#include <errno.h>
#include <stdlib.h>
#include <string.h>

// VP8 has 12 coefficient tokens; probabilities cover 11 internal nodes.
#define NUM_DCT_TOKENS 12

// Pull in the same RFC-aligned tables as the decoder uses.
static const uint8_t coeff_update_probs[4][8][3][NUM_DCT_TOKENS - 1] =
#include "../decoder/vp8_tokens_tables_coeff_update_probs.inc"
;

static const uint8_t default_coeff_probs[4][8][3][NUM_DCT_TOKENS - 1] =
#include "../decoder/vp8_tokens_tables_default_coeff_probs.inc"
;

typedef enum {
	VP8_I16_DC_PRED = 0,
	VP8_I16_V_PRED = 1,
	VP8_I16_H_PRED = 2,
	VP8_I16_TM_PRED = 3,
	VP8_B_PRED = 4,
} intra_mbmode;

typedef enum {
	B_DC_PRED = 0,
	B_TM_PRED,
	B_VE_PRED,
	B_HE_PRED,
	B_LD_PRED,
	B_RD_PRED,
	B_VR_PRED,
	B_VL_PRED,
	B_HD_PRED,
	B_HU_PRED,
	num_intra_bmodes
} intra_bmode;

// Tree indices are even node offsets; leaves are negative symbols.
static const int8_t bmode_tree[2 * (num_intra_bmodes - 1)] = {
	-B_DC_PRED, 2,
	-B_TM_PRED, 4,
	-B_VE_PRED, 6,
	8, 12,
	-B_HE_PRED, 10,
	-B_RD_PRED, -B_VR_PRED,
	-B_LD_PRED, 14,
	-B_VL_PRED, 16,
	-B_HD_PRED, -B_HU_PRED,
};

static const uint8_t kf_bmode_prob[num_intra_bmodes][num_intra_bmodes][num_intra_bmodes - 1] =
#include "../decoder/vp8_tokens_tables_kf_bmode_prob.inc"
;

uint8_t enc_vp8_keyframe_bmode_from_ymode(uint8_t m) {
	switch (m) {
		case VP8_I16_DC_PRED: return B_DC_PRED;
		case VP8_I16_V_PRED: return B_VE_PRED;
		case VP8_I16_H_PRED: return B_HE_PRED;
		case VP8_I16_TM_PRED: return B_TM_PRED;
		default: return B_DC_PRED;
	}
}

// Keyframe ymode/uv mode trees/probs: match decoder.
static const int8_t kf_ymode_tree[2 * (5 - 1)] = {
	-4, 2,
	4, 6,
	-0, -1,
	-2, -3,
};
static const uint8_t kf_ymode_prob[5 - 1] = {145, 156, 163, 128};

static const int8_t uv_mode_tree[2 * (4 - 1)] = {
	-0, 2,
	-1, 4,
	-2, -3,
};
static const uint8_t kf_uv_mode_prob[4 - 1] = {142, 114, 183};

typedef enum {
	DCT_0 = 0,
	DCT_1,
	DCT_2,
	DCT_3,
	DCT_4,
	dct_cat1,
	dct_cat2,
	dct_cat3,
	dct_cat4,
	dct_cat5,
	dct_cat6,
	dct_eob,
	num_dct_tokens
} dct_token;

typedef struct {
	uint16_t nodes;
	uint16_t right;
} CoeffTokenPath;

// VP8 coefficient tree paths, indexed by probability node (increasing along
// each path). `right` marks the visited nodes whose coded bit is one.
static const CoeffTokenPath coeff_token_paths[num_dct_tokens] = {
	[DCT_0] = {0x003, 0x001},
	[DCT_1] = {0x007, 0x003},
	[DCT_2] = {0x01f, 0x007},
	[DCT_3] = {0x03f, 0x017},
	[DCT_4] = {0x03f, 0x037},
	[dct_cat1] = {0x0cf, 0x00f},
	[dct_cat2] = {0x0cf, 0x08f},
	[dct_cat3] = {0x34f, 0x04f},
	[dct_cat4] = {0x34f, 0x24f},
	[dct_cat5] = {0x54f, 0x14f},
	[dct_cat6] = {0x54f, 0x54f},
	[dct_eob] = {0x001, 0x000},
};

static inline unsigned coeff_path_nodes(CoeffTokenPath path, int prev_token_was_zero) {
	// A zero coefficient suppresses the EOB decision at the root of the next token.
	return (unsigned)path.nodes & (~1u | (unsigned)!prev_token_was_zero);
}

static const uint8_t coeff_bands[16] = {0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7};
static const uint8_t zigzag[16] = {0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15};

int enc_vp8_last_ac(const int16_t coeffs[16]) {
	for (int i = 15; i > 0; i--) if (coeffs[zigzag[i]]) return zigzag[i];
	return 0;
}

static const uint8_t Pcat1[] = {159, 0};
static const uint8_t Pcat2[] = {165, 145, 0};
static const uint8_t Pcat3[] = {173, 148, 140, 0};
static const uint8_t Pcat4[] = {176, 155, 140, 135, 0};
static const uint8_t Pcat5[] = {180, 157, 141, 134, 130, 0};
static const uint8_t Pcat6[] = {254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0};

static void write_u16le(uint8_t* dst, uint16_t v) {
	dst[0] = (uint8_t)(v & 0xFFu);
	dst[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void write_u24le(uint8_t* dst, uint32_t v) {
	dst[0] = (uint8_t)v;
	dst[1] = (uint8_t)(v >> 8);
	dst[2] = (uint8_t)(v >> 16);
}

static void write_vp8_frame_tag(uint8_t dst3[3], uint32_t first_partition_len) {
	uint32_t tag = 0;
	uint32_t frame_type = 0;
	uint32_t version = 0;
	uint32_t show_frame = 1;
	uint32_t part = first_partition_len & 0x7FFFFu;
	tag |= (frame_type & 1u) << 0;
	tag |= (version & 7u) << 1;
	tag |= (show_frame & 1u) << 4;
	tag |= (part & 0x7FFFFu) << 5;

	write_u24le(dst3, tag);
}

static void write_keyframe_start_code_and_dims(uint8_t dst7[7], uint16_t width, uint16_t height) {
	dst7[0] = 0x9Du;
	dst7[1] = 0x01u;
	dst7[2] = 0x2Au;
	uint16_t wfield = (uint16_t)(width & 0x3FFFu);
	uint16_t hfield = (uint16_t)(height & 0x3FFFu);
	write_u16le(&dst7[3], wfield);
	write_u16le(&dst7[5], hfield);
}

static void enc_write_q_delta(EncBoolEncoder* e, int8_t delta) {
	if (delta == 0) {
		enc_bool_put(e, 128, 0);
		return;
	}
	enc_bool_put(e, 128, 1);
	// 4-bit signed magnitude per decoder parse (bool_decode_sint(d, 4)).
	int v = delta;
	if (v < -15) v = -15;
	if (v > 15) v = 15;
	int sign = (v < 0);
	int mag = sign ? -v : v;
	enc_bool_put_literal(e, (uint32_t)mag, 4);
	enc_bool_put(e, 128, sign);
}

static int tree_contains_symbol(const int8_t* tree, int node, int symbol) {
	const int8_t left = tree[node + 0];
	const int8_t right = tree[node + 1];
	if (left <= 0) {
		if (-left == symbol) return 1;
	} else {
		if (tree_contains_symbol(tree, (int)left, symbol)) return 1;
	}
	if (right <= 0) {
		if (-right == symbol) return 1;
	} else {
		if (tree_contains_symbol(tree, (int)right, symbol)) return 1;
	}
	return 0;
}

static void enc_treed_write(EncBoolEncoder* e, const int8_t* tree, const uint8_t* probs, int start_node, int symbol) {
	int node = start_node;
	for (;;) {
		const int8_t left = tree[node + 0];
		const int8_t right = tree[node + 1];
		const uint8_t p = probs[(unsigned)node >> 1];

		int go_right = 0;
		if (left <= 0) {
			go_right = (-left == symbol) ? 0 : 1;
		} else {
			go_right = tree_contains_symbol(tree, (int)left, symbol) ? 0 : 1;
		}

		enc_bool_put(e, p, go_right);
		const int next = go_right ? (int)right : (int)left;
		if (next <= 0) return;
		node = next;
	}
}

typedef struct {
	uint32_t range, shifts;
} TokenCounter;

static inline void token_put(EncBoolEncoder* e, TokenCounter* counter, uint8_t prob, int bit) {
	if (!counter) {
		enc_bool_put(e, prob, bit);
		return;
	}
	// Carry propagation changes byte values, never the interval width or length.
	const uint32_t split = enc_bool_split(counter->range, prob);
	const uint32_t width = bit ? counter->range - split : split;
	const unsigned shift = (unsigned)__builtin_clz(width) - 24u;
	counter->range = width << shift;
	counter->shifts += shift;
}

static void enc_write_extra(EncBoolEncoder* e, TokenCounter* counter, const uint8_t* probs, uint32_t extra) {
	int bits = 0;
	for (const uint8_t* p = probs; *p; ++p) bits++;
	for (int i = bits - 1; i >= 0; --i) {
		int bit = (int)((extra >> (uint32_t)i) & 1u);
		token_put(e, counter, probs[bits - 1 - i], bit);
	}
}

// Forward declaration for encoder-side estimation helpers.
static dct_token token_for_abs(int abs_value, uint32_t* out_extra, const uint8_t** out_extraprobs);

// --- Entropy-style token cost estimation (Q8 bits) ---
//
// We approximate -log2(p) with a small fixed-point helper that avoids libm.
// This is used only for encoder-side RDO experiments.

static inline uint32_t log2_q8_u16(uint32_t x) {
	// Returns log2(x) in Q8 for x in [1..256].
	// Uses a simple linear approximation within each power-of-two interval.
	if (x == 0) return 0;
	if (x >= 256u) return 8u << 8;
	// floor(log2(x))
	const uint32_t l = 31u - (unsigned)__builtin_clz(x);
	// Normalize to [128..255] with shift.
	const uint32_t shift = 7u - l;
	uint32_t m = x << shift; // 128..255
	uint32_t frac = (m - 128u); // 0..127
	// Approximate log2(m/128) ~= frac/128.
	uint32_t frac_q8 = (frac << 8) / 128u;
	return (l << 8) + frac_q8;
}

static inline uint32_t cost_prob_q8(uint32_t p256) {
	// p256 is probability scaled to [0..256]. Returns -log2(p256/256) in Q8 bits.
	if (p256 == 0u) return 1u << 30;
	if (p256 >= 256u) return 0u;
	const uint32_t log2p_q8 = log2_q8_u16(p256);
	const uint32_t log2p_over_256_q8 = (log2p_q8 <= (8u << 8)) ? ((8u << 8) - log2p_q8) : 0u;
	return log2p_over_256_q8;
}

static inline uint32_t cost_bool_put_q8(uint8_t prob, int bit) {
	// enc_bool_put probability is prob/256 for bit=0, and (256-prob)/256 for bit=1.
	uint32_t p = (uint32_t)prob;
	uint32_t p256 = bit ? (256u - p) : p;
	return cost_prob_q8(p256);
}

static int cost_tree_contains_symbol(const int8_t* tree, int node, int symbol) {
	const int8_t left = tree[node + 0];
	const int8_t right = tree[node + 1];
	if (left <= 0) {
		if (-left == symbol) return 1;
	} else {
		if (cost_tree_contains_symbol(tree, (int)left, symbol)) return 1;
	}
	if (right <= 0) {
		if (-right == symbol) return 1;
	} else {
		if (cost_tree_contains_symbol(tree, (int)right, symbol)) return 1;
	}
	return 0;
}

static uint32_t cost_treed_write_q8(const int8_t* tree, const uint8_t* probs, int start_node, int symbol) {
	uint32_t cost = 0;
	int node = start_node;
	for (;;) {
		const int8_t left = tree[node + 0];
		const int8_t right = tree[node + 1];
		const uint8_t p = probs[(unsigned)node >> 1];

		int go_right = 0;
		if (left <= 0) {
			go_right = (-left == symbol) ? 0 : 1;
		} else {
			go_right = cost_tree_contains_symbol(tree, (int)left, symbol) ? 0 : 1;
		}

		cost += cost_bool_put_q8(p, go_right);
		const int next = go_right ? (int)right : (int)left;
		if (next <= 0) return cost;
		node = next;
	}
}

static uint32_t cost_write_extra_q8(const uint8_t* probs, uint32_t extra) {
	uint32_t cost = 0;
	int bits = 0;
	for (const uint8_t* p = probs; *p; ++p) bits++;
	for (int i = bits - 1; i >= 0; --i) {
		int bit = (int)((extra >> (uint32_t)i) & 1u);
		cost += cost_bool_put_q8(probs[bits - 1 - i], bit);
	}
	return cost;
}

uint32_t enc_vp8_estimate_keyframe_ymode_bits_q8(int ymode) {
	if (ymode < 0) ymode = 0;
	if (ymode > 4) ymode = 4;
	return cost_treed_write_q8(kf_ymode_tree, kf_ymode_prob, 0, ymode);
}

uint32_t enc_vp8_estimate_keyframe_uv_mode_bits_q8(int uv_mode) {
	if (uv_mode < 0) uv_mode = 0;
	if (uv_mode > 3) uv_mode = 3;
	return cost_treed_write_q8(uv_mode_tree, kf_uv_mode_prob, 0, uv_mode);
}

uint32_t enc_vp8_estimate_keyframe_bmode_bits_q8(int above_bmode, int left_bmode, int bmode) {
	if (above_bmode < 0) above_bmode = 0;
	if (above_bmode >= (int)num_intra_bmodes) above_bmode = 0;
	if (left_bmode < 0) left_bmode = 0;
	if (left_bmode >= (int)num_intra_bmodes) left_bmode = 0;
	if (bmode < 0) bmode = 0;
	if (bmode >= (int)num_intra_bmodes) bmode = 0;
	return cost_treed_write_q8(bmode_tree, kf_bmode_prob[above_bmode][left_bmode], 0, bmode);
}

static uint32_t cost_write_coeff_token_q8(const uint8_t probs[num_dct_tokens - 1], int prev_token_was_zero, int token) {
	const CoeffTokenPath path = coeff_token_paths[token];
	uint32_t cost = 0;
	for (unsigned nodes = coeff_path_nodes(path, prev_token_was_zero); nodes != 0; nodes &= nodes - 1u) {
		const unsigned i = (unsigned)__builtin_ctz(nodes);
		cost += cost_bool_put_q8(probs[i], (path.right >> i) & 1);
	}
	return cost;
}

static uint64_t trellis_error(int16_t original, int level, int step) {
	const int64_t error = (int)original - (int16_t)(level * step);
	return (uint64_t)(error * error) * 512u;
}

void enc_vp8_trellis(int16_t block[16], const int16_t original[16], int dc_step, int ac_step,
                        int plane_idx, int first_coeff, uint8_t left_has, uint8_t above_has,
                        uint32_t lambda, const uint8_t coeff_probs_override[4][8][3][11]) {
	const uint8_t (*plane)[3][num_dct_tokens - 1] =
		coeff_probs_override ? coeff_probs_override[plane_idx] : default_coeff_probs[plane_idx];
	uint64_t cost[17][3] = {{0}};
	uint64_t zero_tail = 0;
	int16_t choice[16][3];
	uint8_t end[16][3];

	for (int pos = 15; pos >= first_coeff; pos--) {
		const int i = zigzag[pos];
		const int base = block[i];
		if (base < -2114 || base > 2114) return;
		const int sign = original[i] < 0 ? -1 : 1;
		const int levels[4] = {base, 0, base - sign, base + sign};
		struct {
			int level;
			dct_token token;
			uint64_t cost;
		} candidates[4];
		int count = 0;
		const int step = pos ? ac_step : dc_step;
		zero_tail += step ? trellis_error(original[i], 0, step) : 0;
		for (int j = 0; j < (step ? 4 : 1); j++) {
			if ((j == 1 && base == 0) || (j == 2 && (base == 0 || base == sign)) ||
			    (j == 3 && base == -sign)) continue;
			const int level = levels[j];
			const int mag = level < 0 ? -level : level;
			if ((pos == 15 && !mag) || mag > 2114) continue;
			uint32_t extra = 0;
			const uint8_t* extra_probs = NULL;
			candidates[count].level = level;
			candidates[count].token = token_for_abs(mag, &extra, &extra_probs);
			const uint32_t extra_bits = (mag ? 256u : 0u) +
			    (extra_probs ? cost_write_extra_q8(extra_probs, extra) : 0u);
			const unsigned next = mag == 0 ? 0u : mag == 1 ? 1u : 2u;
			candidates[count++].cost = (step ? trellis_error(original[i], level, step) : 0u) +
			    (uint64_t)lambda * extra_bits + cost[pos + 1][next];
		}
		for (int ctx = 0; ctx < 3; ctx++) {
			const uint8_t* probs = plane[coeff_bands[pos]][ctx];
			const int previous_zero = pos != first_coeff && ctx == 0;
			uint64_t best = UINT64_MAX;
			choice[pos][ctx] = 0;
			end[pos][ctx] = 0;
			if (!previous_zero && (step || base == 0)) {
				best = zero_tail + (uint64_t)lambda * cost_bool_put_q8(probs[0], 0);
				end[pos][ctx] = 1;
			}
			for (int j = 0; j < count; j++) {
				const uint32_t bits = cost_write_coeff_token_q8(probs, previous_zero, candidates[j].token);
				const uint64_t score = (uint64_t)lambda * bits + candidates[j].cost;
				if (score < best) {
					best = score;
					end[pos][ctx] = 0;
					choice[pos][ctx] = (int16_t)candidates[j].level;
				}
			}
			cost[pos][ctx] = best;
		}
	}

	unsigned ctx = (unsigned)left_has + above_has;
	for (int pos = first_coeff; pos < 16; pos++) {
		if (end[pos][ctx]) {
			for (; pos < 16; pos++) block[zigzag[pos]] = 0;
			break;
		}
		const int level = choice[pos][ctx];
		block[zigzag[pos]] = (int16_t)level;
		ctx = level == 0 ? 0u : (level == 1 || level == -1) ? 1u : 2u;
	}
}

static uint32_t cost_block_q8(const uint8_t coeff_probs_plane[8][3][num_dct_tokens - 1],
			      int first_coeff,
			      uint8_t left_has,
			      uint8_t above_has,
			      const int16_t block[16],
			      uint8_t* out_has_coeffs) {
	uint32_t cost = 0;
	int ctx3 = (int)left_has + (int)above_has;
	int prev_token_was_zero = 0;
	int current_has_coeffs = 0;

	int last_nz = -1;
	for (int i = first_coeff; i < 16; i++) {
		int v = (int)block[zigzag[i]];
		if (v != 0) last_nz = i;
	}

	if (last_nz < 0) {
		int band = (int)coeff_bands[first_coeff];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];
		cost += cost_bool_put_q8(probs[0], 0);
		if (out_has_coeffs) *out_has_coeffs = 0;
		return cost;
	}

	for (int i = first_coeff; i <= last_nz; i++) {
		int band = (int)coeff_bands[i];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];

		int v = (int)block[zigzag[i]];
		int abs_value = (v < 0) ? -v : v;

		uint32_t extra = 0;
		const uint8_t* extra_probs = NULL;
		dct_token tok = token_for_abs(abs_value, &extra, &extra_probs);

		cost += cost_write_coeff_token_q8(probs, prev_token_was_zero, (int)tok);
		if (tok >= dct_cat1 && tok <= dct_cat6) {
			cost += cost_write_extra_q8(extra_probs, extra);
		}
		if (abs_value != 0) {
			cost += cost_bool_put_q8(128, v < 0);
			current_has_coeffs = 1;
		}

		if (abs_value == 0) ctx3 = 0;
		else if (abs_value == 1) ctx3 = 1;
		else ctx3 = 2;

		prev_token_was_zero = (tok == DCT_0);
	}

	if (last_nz < 15) {
		int i = last_nz + 1;
		int band = (int)coeff_bands[i];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];
		cost += cost_bool_put_q8(probs[0], 0);
	}

	if (out_has_coeffs) *out_has_coeffs = (uint8_t)current_has_coeffs;
	return cost;
}

uint32_t enc_vp8_estimate_keyframe_block_token_bits_q8(int coeff_plane,
					      int first_coeff,
					      uint8_t left_has,
					      uint8_t above_has,
					      const int16_t block[16],
					      uint8_t* out_has_coeffs) {
	return enc_vp8_estimate_keyframe_block_token_bits_q8_probs(
	    coeff_plane, first_coeff, left_has, above_has, block, out_has_coeffs, /*coeff_probs_override=*/NULL);
}

uint32_t enc_vp8_estimate_keyframe_block_token_bits_q8_probs(int coeff_plane,
						    int first_coeff,
						    uint8_t left_has,
						    uint8_t above_has,
						    const int16_t block[16],
						    uint8_t* out_has_coeffs,
						    const uint8_t coeff_probs_override[4][8][3][11]) {
	if (coeff_plane < 0) coeff_plane = 0;
	if (coeff_plane > 3) coeff_plane = 3;
	if (first_coeff < 0) first_coeff = 0;
	if (first_coeff > 15) first_coeff = 15;
	if (coeff_probs_override) {
		return cost_block_q8(coeff_probs_override[coeff_plane], first_coeff, left_has, above_has, block, out_has_coeffs);
	}
	return cost_block_q8(default_coeff_probs[coeff_plane], first_coeff, left_has, above_has, block, out_has_coeffs);
}

uint32_t enc_vp8_estimate_keyframe_mb_token_bits_q8(int ymode, const int16_t* mb_coeffs) {
	if (!mb_coeffs) return 0;
	// External contexts assumed 0.
	uint32_t cost = 0;
	const int has_y2 = (ymode != (int)VP8_B_PRED);

	uint8_t above_y[4] = {0, 0, 0, 0};
	uint8_t above_u[2] = {0, 0};
	uint8_t above_v[2] = {0, 0};
	uint8_t above_y2 = 0;
	uint8_t left_y[4] = {0, 0, 0, 0};
	uint8_t left_u[2] = {0, 0};
	uint8_t left_v[2] = {0, 0};
	uint8_t left_y2_flag = 0;

	// Y2
	if (has_y2) {
		uint8_t has = 0;
		cost += enc_vp8_estimate_keyframe_block_token_bits_q8(1, 0, left_y2_flag, above_y2, mb_coeffs, &has);
		above_y2 = has;
		left_y2_flag = has;
	} else {
		above_y2 = 0;
		left_y2_flag = 0;
	}

	// Y blocks
	uint8_t y_has[4][4];
	for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;
	const int y_plane = has_y2 ? 0 : 3;
	const int first_coeff = has_y2 ? 1 : 0;
	const int16_t* y = mb_coeffs + 16;
	for (int rr = 0; rr < 4; rr++) {
		for (int cc = 0; cc < 4; cc++) {
			uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
			uint8_t above_has = (rr == 0) ? above_y[cc] : y_has[rr - 1][cc];
			uint8_t has = 0;
			cost += enc_vp8_estimate_keyframe_block_token_bits_q8(y_plane,
									      first_coeff,
									      left_has,
									      above_has,
									      y + (rr * 4 + cc) * 16,
									      &has);
			y_has[rr][cc] = has;
		}
	}
	for (int cc = 0; cc < 4; cc++) above_y[cc] = y_has[3][cc];
	for (int rr = 0; rr < 4; rr++) left_y[rr] = y_has[rr][3];

	// U blocks (2x2)
	uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
	const int16_t* u = y + (16 * 16);
	for (int rr = 0; rr < 2; rr++) {
		for (int cc = 0; cc < 2; cc++) {
			uint8_t left_has = (cc == 0) ? left_u[rr] : u_has[rr][cc - 1];
			uint8_t above_has = (rr == 0) ? above_u[cc] : u_has[rr - 1][cc];
			uint8_t has = 0;
			cost += enc_vp8_estimate_keyframe_block_token_bits_q8(2, 0, left_has, above_has, u + (rr * 2 + cc) * 16, &has);
			u_has[rr][cc] = has;
		}
	}
	for (int cc = 0; cc < 2; cc++) above_u[cc] = u_has[1][cc];
	for (int rr = 0; rr < 2; rr++) left_u[rr] = u_has[rr][1];

	// V blocks (2x2)
	uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
	const int16_t* v = u + (4 * 16);
	for (int rr = 0; rr < 2; rr++) {
		for (int cc = 0; cc < 2; cc++) {
			uint8_t left_has = (cc == 0) ? left_v[rr] : v_has[rr][cc - 1];
			uint8_t above_has = (rr == 0) ? above_v[cc] : v_has[rr - 1][cc];
			uint8_t has = 0;
			cost += enc_vp8_estimate_keyframe_block_token_bits_q8(2, 0, left_has, above_has, v + (rr * 2 + cc) * 16, &has);
			v_has[rr][cc] = has;
		}
	}
	for (int cc = 0; cc < 2; cc++) above_v[cc] = v_has[1][cc];
	for (int rr = 0; rr < 2; rr++) left_v[rr] = v_has[rr][1];

	return cost;
}

static dct_token token_for_abs(int abs_value, uint32_t* out_extra, const uint8_t** out_extraprobs) {
	// VP8 token categories cap the representable magnitude.
	// cat6 uses 11 extra bits with base 67 => max abs_value = 67 + (2^11 - 1).
	// If we don't clamp, values larger than this silently lose high bits when
	// writing the 11-bit extra payload, corrupting coefficients on decode.
	{
		const int cat6_base = 67;
		const int cat6_extra_max = (1 << 11) - 1;
		const int abs_max = cat6_base + cat6_extra_max;
		if (abs_value > abs_max) abs_value = abs_max;
	}
	*out_extra = 0;
	*out_extraprobs = NULL;
	if (abs_value <= 0) return DCT_0;
	if (abs_value <= 4) return (dct_token)abs_value; // DCT_1..DCT_4

	// Categories match decoder.
	// cat1: 5..6 (1 bit)
	// cat2: 7..10 (2 bits)
	// cat3: 11..18 (3 bits)
	// cat4: 19..34 (4 bits)
	// cat5: 35..66 (5 bits)
	// cat6: 67.. (11 bits)
	if (abs_value <= 6) {
		*out_extra = (uint32_t)(abs_value - 5);
		*out_extraprobs = Pcat1;
		return dct_cat1;
	}
	if (abs_value <= 10) {
		*out_extra = (uint32_t)(abs_value - 7);
		*out_extraprobs = Pcat2;
		return dct_cat2;
	}
	if (abs_value <= 18) {
		*out_extra = (uint32_t)(abs_value - 11);
		*out_extraprobs = Pcat3;
		return dct_cat3;
	}
	if (abs_value <= 34) {
		*out_extra = (uint32_t)(abs_value - 19);
		*out_extraprobs = Pcat4;
		return dct_cat4;
	}
	if (abs_value <= 66) {
		*out_extra = (uint32_t)(abs_value - 35);
		*out_extraprobs = Pcat5;
		return dct_cat5;
	}
	*out_extra = (uint32_t)(abs_value - 67);
	*out_extraprobs = Pcat6;
	return dct_cat6;
}

static void enc_write_coeff_token(EncBoolEncoder* e, TokenCounter* counter, const uint8_t probs[num_dct_tokens - 1],
                                  int prev_token_was_zero, int token) {
	const CoeffTokenPath path = coeff_token_paths[token];
	for (unsigned nodes = coeff_path_nodes(path, prev_token_was_zero); nodes != 0; nodes &= nodes - 1u) {
		const unsigned i = (unsigned)__builtin_ctz(nodes);
		token_put(e, counter, probs[i], (path.right >> i) & 1);
	}
}

static int enc_block(EncBoolEncoder* e, TokenCounter* counter,
				 const uint8_t coeff_probs_plane[8][3][num_dct_tokens - 1],
				 int first_coeff,
				 uint8_t left_has,
				 uint8_t above_has,
				 const int16_t block[16]) {
	int ctx3 = (int)left_has + (int)above_has;
	int prev_token_was_zero = 0;
	int current_has_coeffs = 0;

	int last_nz = -1;
	for (int i = first_coeff; i < 16; i++) {
		int v = (int)block[zigzag[i]];
		if (v != 0) last_nz = i;
	}

	// All remaining coefficients are 0 => immediate EOB.
	if (last_nz < 0) {
		int band = (int)coeff_bands[first_coeff];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];
		token_put(e, counter, probs[0], 0);
		return 0;
	}

	for (int i = first_coeff; i <= last_nz; i++) {
		int band = (int)coeff_bands[i];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];

		int v = (int)block[zigzag[i]];
		int abs_value = (v < 0) ? -v : v;

		uint32_t extra = 0;
		const uint8_t* extra_probs = NULL;
		dct_token tok = token_for_abs(abs_value, &extra, &extra_probs);

		enc_write_coeff_token(e, counter, probs, prev_token_was_zero, (int)tok);
		if (tok >= dct_cat1 && tok <= dct_cat6) {
			enc_write_extra(e, counter, extra_probs, extra);
		}
		if (abs_value != 0) {
			token_put(e, counter, 128, v < 0);
			current_has_coeffs = 1;
		}

		if (abs_value == 0) ctx3 = 0;
		else if (abs_value == 1) ctx3 = 1;
		else ctx3 = 2;

		prev_token_was_zero = (tok == DCT_0);
	}

	// If we didn't end exactly at the last coefficient, emit EOB.
	if (last_nz < 15) {
		int i = last_nz + 1;
		int band = (int)coeff_bands[i];
		const uint8_t* probs = coeff_probs_plane[band][ctx3];
		token_put(e, counter, probs[0], 0);
	}

	return current_has_coeffs;
}
static uint8_t edge_nonzero(const int16_t* block) {
	for (unsigned i = 0; i < 16; i++) if (block[i]) return 1;
	return 0;
}

int enc_vp8_mb_has_coeffs(const int16_t* mb) {
	for (unsigned i = 0; i < 25 * 16; i++) if (mb[i]) return 1;
	return 0;
}

void enc_vp8_commit_edges(EncTokenEdge* left, EncTokenEdge* above, const int16_t* mb, int i16) {
	if (i16) left->y2 = above->y2 = edge_nonzero(mb);
	for (unsigned i = 0; i < 4; i++) {
		left->y[i] = edge_nonzero(mb + 16 * (4 + 4 * i));
		above->y[i] = edge_nonzero(mb + 16 * (13 + i));
	}
	for (unsigned i = 0; i < 2; i++) {
		left->u[i] = edge_nonzero(mb + 16 * (18 + 2 * i));
		above->u[i] = edge_nonzero(mb + 16 * (19 + i));
		left->v[i] = edge_nonzero(mb + 16 * (22 + 2 * i));
		above->v[i] = edge_nonzero(mb + 16 * (23 + i));
	}
}

static uint32_t coder_progress_q8(const TokenCounter* counter, uint32_t* range) {
	const uint32_t bits = counter->shifts * 256u + cost_prob_q8(counter->range) - cost_prob_q8(*range);
	*range = counter->range;
	return bits;
}

uint32_t enc_vp8_replay_bpred(uint32_t* range, uint8_t left, uint8_t above, const int16_t block[16],
                             const uint8_t probs[4][8][3][11]) {
	TokenCounter counter = {*range, 0};
	enc_block(NULL, &counter, probs ? probs[3] : default_coeff_probs[3], 0, left, above, block);
	return coder_progress_q8(&counter, range);
}

uint32_t enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(int ymode,
								const int16_t* mb_coeffs,
								const uint8_t coeff_probs_override[4][8][3][11],
								const EncTokenEdge* left, const EncTokenEdge* above,
								uint32_t* range) {
	if (!mb_coeffs) return 0;
	const uint8_t (*coeff_probs)[8][3][num_dct_tokens - 1] = coeff_probs_override ? coeff_probs_override : default_coeff_probs;

	TokenCounter counter = {range ? *range : 255u, 0};

	const int has_y2 = (ymode != (int)VP8_B_PRED);

	if (has_y2) {
		(void)enc_block(NULL, &counter, coeff_probs[1], 0, left ? left->y2 : 0, above ? above->y2 : 0, mb_coeffs);
	}

	// Y blocks
	{
		uint8_t above_y[4] = {0, 0, 0, 0};
		uint8_t left_y[4] = {0, 0, 0, 0};
		if (above) memcpy(above_y, above->y, 4);
		if (left) memcpy(left_y, left->y, 4);
		uint8_t y_has[4][4];
		for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;

		const int y_plane = has_y2 ? 0 : 3;
		const int first_coeff = has_y2 ? 1 : 0;
		const int16_t* y = mb_coeffs + 16;
		for (int rr = 0; rr < 4; rr++) {
			for (int cc = 0; cc < 4; cc++) {
				uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_y[cc] : y_has[rr - 1][cc];
				int has = enc_block(NULL, &counter, coeff_probs[y_plane], first_coeff, left_has, above_has, y + (rr * 4 + cc) * 16);
				y_has[rr][cc] = (uint8_t)has;
			}
		}
	}

	// U blocks (2x2)
	{
		uint8_t above_u[2] = {0, 0};
		uint8_t left_u[2] = {0, 0};
		if (above) memcpy(above_u, above->u, 2);
		if (left) memcpy(left_u, left->u, 2);
		uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
		const int16_t* u = mb_coeffs + 16 + (16 * 16);
		for (int rr = 0; rr < 2; rr++) {
			for (int cc = 0; cc < 2; cc++) {
				uint8_t left_has = (cc == 0) ? left_u[rr] : u_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_u[cc] : u_has[rr - 1][cc];
				int has = enc_block(NULL, &counter, coeff_probs[2], 0, left_has, above_has, u + (rr * 2 + cc) * 16);
				u_has[rr][cc] = (uint8_t)has;
			}
		}
	}

	// V blocks (2x2)
	{
		uint8_t above_v[2] = {0, 0};
		uint8_t left_v[2] = {0, 0};
		if (above) memcpy(above_v, above->v, 2);
		if (left) memcpy(left_v, left->v, 2);
		uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
		const int16_t* v = mb_coeffs + 16 + (16 * 16) + (4 * 16);
		for (int rr = 0; rr < 2; rr++) {
			for (int cc = 0; cc < 2; cc++) {
				uint8_t left_has = (cc == 0) ? left_v[rr] : v_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_v[cc] : v_has[rr - 1][cc];
				int has = enc_block(NULL, &counter, coeff_probs[2], 0, left_has, above_has, v + (rr * 2 + cc) * 16);
				v_has[rr][cc] = (uint8_t)has;
			}
		}
	}

	if (range) return coder_progress_q8(&counter, range);
	// The first byte takes 24 shifts, subsequent bytes eight. Finish writes four.
	const uint32_t bytes = counter.shifts < 24 ? 0 : (counter.shifts - 16) / 8;
	return (bytes + 4) << 11;
}

// --- Coefficient probability adaptation (keyframes only) ---

static void count_coeff_path(uint32_t node_counts[num_dct_tokens - 1][2], int prev_token_was_zero, int token) {
	const CoeffTokenPath path = coeff_token_paths[token];
	for (unsigned nodes = coeff_path_nodes(path, prev_token_was_zero); nodes != 0; nodes &= nodes - 1u) {
		const unsigned i = (unsigned)__builtin_ctz(nodes);
		node_counts[i][(path.right >> i) & 1]++;
	}
}

static int count_block_coeff_prob_branches(uint32_t counts[4][8][3][num_dct_tokens - 1][2],
					  int coeff_plane,
					  int first_coeff,
					  uint8_t left_has,
					  uint8_t above_has,
					  const int16_t block[16]) {
	int ctx3 = (int)left_has + (int)above_has;
	int prev_token_was_zero = 0;
	int current_has_coeffs = 0;

	int last_nz = -1;
	for (int i = first_coeff; i < 16; i++) {
		int v = (int)block[zigzag[i]];
		if (v != 0) last_nz = i;
	}

	// All remaining coefficients are 0 => immediate EOB.
	if (last_nz < 0) {
		int band = (int)coeff_bands[first_coeff];
		counts[coeff_plane][band][ctx3][0][0]++;
		return 0;
	}

	for (int i = first_coeff; i <= last_nz; i++) {
		int band = (int)coeff_bands[i];

		int v = (int)block[zigzag[i]];
		int abs_value = (v < 0) ? -v : v;

		uint32_t extra = 0;
		const uint8_t* extra_probs = NULL;
		dct_token tok = token_for_abs(abs_value, &extra, &extra_probs);

		count_coeff_path(counts[coeff_plane][band][ctx3], prev_token_was_zero, (int)tok);

		if (abs_value != 0) current_has_coeffs = 1;

		if (abs_value == 0) ctx3 = 0;
		else if (abs_value == 1) ctx3 = 1;
		else ctx3 = 2;

		prev_token_was_zero = (tok == DCT_0);
	}

	// If we didn't end exactly at the last coefficient, emit EOB (always from root).
	if (last_nz < 15) {
		int i = last_nz + 1;
		int band = (int)coeff_bands[i];
		counts[coeff_plane][band][ctx3][0][0]++;
	}

	return current_has_coeffs;
}

static void enc_write_segmentation(EncBoolEncoder* e, const EncVp8Segmentation* seg) {
	enc_bool_put(e, 128, seg != NULL);
	if (!seg) return;

	enc_bool_put(e, 128, 1); // update_mb_segmentation_map
	enc_bool_put(e, 128, 1); // update_segment_feature_data
	enc_bool_put(e, 128, 0); // delta mode
	for (int i = 0; i < 4; i++) {
		const int delta = seg->dq[i];
		enc_bool_put(e, 128, delta != 0);
		if (delta != 0) {
			enc_bool_put_literal(e, (uint32_t)(delta < 0 ? -delta : delta), 7);
			enc_bool_put(e, 128, delta < 0);
		}
	}
	for (int i = 0; i < 4; i++) enc_bool_put(e, 128, 0); // no filter deltas

	for (int i = 0; i < 3; i++) {
		enc_bool_put(e, 128, seg->prob[i] != 255);
		if (seg->prob[i] != 255) enc_bool_put_literal(e, seg->prob[i], 8);
	}
}

static void enc_part0_for_grid(EncBoolEncoder* e,
							  uint32_t mb_cols,
							  uint32_t mb_rows,
							  uint8_t q_index,
							  int8_t y1_dc_delta_q,
							  int8_t y2_dc_delta_q,
							  int8_t y2_ac_delta_q,
							  int8_t uv_dc_delta_q,
							  int8_t uv_ac_delta_q,
					  const uint8_t* mb_skip_coeff,
					  uint8_t prob_skip_false,
							  const uint8_t* y_modes,
							  const uint8_t* uv_modes,
							  const uint8_t* b_modes,
							  const EncVp8LoopFilterParams* lf,
							  const EncVp8Segmentation* segmentation,
							  unsigned token_partitions,
							  const uint8_t coeff_probs_override[4][8][3][num_dct_tokens - 1]) {
	// Match decoder parse order in src/decoder/vp8_tokens.c.
	enc_bool_put(e, 128, 0);        // color_space
	enc_bool_put(e, 128, 0);        // clamping_type

	enc_write_segmentation(e, segmentation);

	uint8_t lf_use_simple = lf ? (uint8_t)(lf->use_simple != 0) : 0;
	uint8_t lf_level = lf ? (uint8_t)(lf->level & 63u) : 0;
	uint8_t lf_sharpness = lf ? (uint8_t)(lf->sharpness & 7u) : 0;
	uint8_t lf_delta_enabled = lf ? (uint8_t)(lf->use_lf_delta != 0) : 0;
	enc_bool_put(e, 128, lf_use_simple ? 1 : 0);
	enc_bool_put_literal(e, lf_level, 6);
	enc_bool_put_literal(e, lf_sharpness, 3);
	enc_bool_put(e, 128, lf_delta_enabled ? 1 : 0);
	if (lf_delta_enabled) {
		// For now, we don't support emitting non-zero deltas; keep defaults.
		enc_bool_put(e, 128, 0); // update = 0
	}

	unsigned log2_partitions = 0;
	while ((1u << log2_partitions) < token_partitions) log2_partitions++;
	enc_bool_put_literal(e, log2_partitions, 2);

	enc_bool_put_literal(e, (uint32_t)(q_index & 127u), 7);  // q_index
	enc_write_q_delta(e, y1_dc_delta_q);
	enc_write_q_delta(e, y2_dc_delta_q);
	enc_write_q_delta(e, y2_ac_delta_q);
	enc_write_q_delta(e, uv_dc_delta_q);
	enc_write_q_delta(e, uv_ac_delta_q);

	enc_bool_put(e, 128, 0); // refresh_entropy_probs

	// Token prob updates.
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 8; j++) {
			for (int k = 0; k < 3; k++) {
				for (int t = 0; t < (NUM_DCT_TOKENS - 1); t++) {
					uint8_t upd = 0;
					uint8_t newp = 0;
					if (coeff_probs_override) {
						newp = coeff_probs_override[i][j][k][t];
						if (newp != default_coeff_probs[i][j][k][t]) upd = 1;
					}
					enc_bool_put(e, coeff_update_probs[i][j][k][t], upd);
					if (upd) {
						enc_bool_put_literal(e, newp, 8);
					}
				}
			}
		}
	}

	if (mb_skip_coeff) {
		enc_bool_put(e, 128, 1); // mb_no_skip_coeff = 1 => mb_skip_coeff present
		enc_bool_put_literal(e, prob_skip_false, 8);
	} else {
		enc_bool_put(e, 128, 0); // mb_no_skip_coeff = 0
	}

	// Subblock mode context predictors (only needed for B_PRED).
	intra_bmode* above_bmodes = (intra_bmode*)malloc((size_t)mb_cols * 4u * sizeof(intra_bmode));
	if (!above_bmodes) {
		e->error = 1;
		return;
	}
	for (uint32_t i = 0; i < mb_cols * 4u; i++) above_bmodes[i] = B_DC_PRED;

	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		intra_bmode left_bmodes[4] = {B_DC_PRED, B_DC_PRED, B_DC_PRED, B_DC_PRED};
		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			uint32_t mb_index = mb_r * mb_cols + mb_c;

			if (segmentation) {
				const unsigned id = segmentation->ids[mb_index];
				enc_bool_put(e, segmentation->prob[0], id >> 1);
				enc_bool_put(e, segmentation->prob[1 + (id >> 1)], id & 1);
			}
			if (mb_skip_coeff) {
				uint8_t skip = mb_skip_coeff[mb_index] ? 1u : 0u;
				enc_bool_put(e, prob_skip_false, skip);
			}

			int ymode = y_modes ? (int)y_modes[mb_index] : 0;
			int uvmode = uv_modes ? (int)uv_modes[mb_index] : 0;
			if (ymode < 0 || ymode > 4) ymode = 0;
			if (uvmode < 0 || uvmode > 3) uvmode = 0;

			enc_treed_write(e, kf_ymode_tree, kf_ymode_prob, 0, ymode);
			if (ymode == (int)VP8_B_PRED) {
				intra_bmode local[4][4];
				for (int rr = 0; rr < 4; rr++)
					for (int cc = 0; cc < 4; cc++) local[rr][cc] = B_DC_PRED;
				for (int rr = 0; rr < 4; rr++) {
					for (int cc = 0; cc < 4; cc++) {
						intra_bmode A = (rr == 0) ? above_bmodes[mb_c * 4u + (uint32_t)cc] : local[rr - 1][cc];
						intra_bmode L = (cc == 0) ? left_bmodes[rr] : local[rr][cc - 1];
						const uint8_t* probs = kf_bmode_prob[A][L];
						int sym = b_modes ? (int)b_modes[(size_t)mb_index * 16u + (size_t)(rr * 4 + cc)] : (int)B_DC_PRED;
						if (sym < 0 || sym >= (int)num_intra_bmodes) sym = (int)B_DC_PRED;
						enc_treed_write(e, bmode_tree, probs, 0, sym);
						local[rr][cc] = (intra_bmode)sym;
					}
				}
				for (int cc = 0; cc < 4; cc++) above_bmodes[mb_c * 4u + (uint32_t)cc] = local[3][cc];
				for (int rr = 0; rr < 4; rr++) left_bmodes[rr] = local[rr][3];
			} else {
				const intra_bmode derived = (intra_bmode)enc_vp8_keyframe_bmode_from_ymode((uint8_t)ymode);
				for (int cc = 0; cc < 4; cc++) above_bmodes[mb_c * 4u + (uint32_t)cc] = derived;
				for (int rr = 0; rr < 4; rr++) left_bmodes[rr] = derived;
			}

			enc_treed_write(e, uv_mode_tree, kf_uv_mode_prob, 0, uvmode);
		}
	}

	free(above_bmodes);
}

static void enc_token_row(EncBoolEncoder* e, uint32_t mb_r, uint32_t mb_cols,
                          const uint8_t* y_modes, const int16_t* coeffs,
                          const uint8_t coeff_probs[4][8][3][num_dct_tokens - 1],
                          const uint8_t* mb_skip_coeff, uint8_t* above) {
	uint8_t* above_y = above;
	uint8_t* above_u = above + 4u * mb_cols;
	uint8_t* above_v = above + 6u * mb_cols;
	uint8_t* above_y2 = above + 8u * mb_cols;
	uint8_t left_y[4] = {0};
	uint8_t left_u[2] = {0};
	uint8_t left_v[2] = {0};
	uint8_t left_y2_flag = 0;
	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
		const size_t mb_index = (size_t)mb_r * (size_t)mb_cols + (size_t)mb_c;
		const int16_t* mb = coeffs + mb_index * coeffs_per_mb;

		int ymode = y_modes ? (int)y_modes[mb_index] : 0;
		int has_y2 = (ymode != (int)VP8_B_PRED);

		if (mb_skip_coeff && mb_skip_coeff[mb_index]) {
				// Skipped macroblocks have no coded residual; reset per-block contexts to all-zero.
				// For Y2, only reset when this MB would have a Y2 block (i.e. not B_PRED).
				if (has_y2) {
					above_y2[mb_c] = 0;
					left_y2_flag = 0;
				}
				for (int cc = 0; cc < 4; cc++) above_y[mb_c * 4u + (uint32_t)cc] = 0;
				for (int rr = 0; rr < 4; rr++) left_y[rr] = 0;
				for (int cc = 0; cc < 2; cc++) above_u[mb_c * 2u + (uint32_t)cc] = 0;
				for (int rr = 0; rr < 2; rr++) left_u[rr] = 0;
				for (int cc = 0; cc < 2; cc++) above_v[mb_c * 2u + (uint32_t)cc] = 0;
				for (int rr = 0; rr < 2; rr++) left_v[rr] = 0;
				continue;
		}

		// Y2
		if (has_y2) {
			uint8_t left_has = left_y2_flag;
			uint8_t above_has = above_y2[mb_c];
			int has = enc_block(e, NULL, coeff_probs[1], 0, left_has, above_has, mb);
			above_y2[mb_c] = (uint8_t)has;
			left_y2_flag = (uint8_t)has;
		} else {
			// With no Y2 coded (B_PRED), do not update Y2 contexts.
			// Per RFC 6386, the Y2 neighbor context for a later MB with Y2 is taken from the
			// most recent MB in the same row/column that had a Y2 block.
		}

		// Y blocks.
		uint8_t y_has[4][4];
		for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;

		const int y_plane = has_y2 ? 0 : 3;
		const int first_coeff = has_y2 ? 1 : 0;

		const int16_t* y = mb + 16;
		for (int rr = 0; rr < 4; rr++) {
			for (int cc = 0; cc < 4; cc++) {
				uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_y[mb_c * 4u + (uint32_t)cc] : y_has[rr - 1][cc];
				int has = enc_block(e, NULL, coeff_probs[y_plane], first_coeff, left_has, above_has, y + (rr * 4 + cc) * 16);
				y_has[rr][cc] = (uint8_t)has;
			}
		}
		for (int cc = 0; cc < 4; cc++) above_y[mb_c * 4u + (uint32_t)cc] = y_has[3][cc];
		for (int rr = 0; rr < 4; rr++) left_y[rr] = y_has[rr][3];

		// U blocks (2x2)
		uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
		const int16_t* u = y + (16 * 16);
		for (int rr = 0; rr < 2; rr++) {
			for (int cc = 0; cc < 2; cc++) {
				uint8_t left_has = (cc == 0) ? left_u[rr] : u_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_u[mb_c * 2u + (uint32_t)cc] : u_has[rr - 1][cc];
				int has = enc_block(e, NULL, coeff_probs[2], 0, left_has, above_has, u + (rr * 2 + cc) * 16);
				u_has[rr][cc] = (uint8_t)has;
			}
		}
		for (int cc = 0; cc < 2; cc++) above_u[mb_c * 2u + (uint32_t)cc] = u_has[1][cc];
		for (int rr = 0; rr < 2; rr++) left_u[rr] = u_has[rr][1];

		// V blocks (2x2)
		uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
		const int16_t* v = u + (4 * 16);
		for (int rr = 0; rr < 2; rr++) {
			for (int cc = 0; cc < 2; cc++) {
				uint8_t left_has = (cc == 0) ? left_v[rr] : v_has[rr][cc - 1];
				uint8_t above_has = (rr == 0) ? above_v[mb_c * 2u + (uint32_t)cc] : v_has[rr - 1][cc];
				int has = enc_block(e, NULL, coeff_probs[2], 0, left_has, above_has, v + (rr * 2 + cc) * 16);
				v_has[rr][cc] = (uint8_t)has;
			}
		}
		for (int cc = 0; cc < 2; cc++) above_v[mb_c * 2u + (uint32_t)cc] = v_has[1][cc];
		for (int rr = 0; rr < 2; rr++) left_v[rr] = v_has[rr][1];
	}
}

static int enc_tokens_for_grid(EncBoolEncoder* writers, unsigned token_partitions,
                               uint32_t mb_cols, uint32_t mb_rows, const uint8_t* y_modes,
                               const int16_t* coeffs,
                               const uint8_t coeff_probs[4][8][3][num_dct_tokens - 1],
                               const uint8_t* mb_skip_coeff) {
	uint8_t* above = calloc(mb_cols, 9u);
	if (!above) {
		errno = ENOMEM;
		return -1;
	}
	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		EncBoolEncoder* e = &writers[vp8_token_partition_for_row(mb_r, token_partitions)];
		enc_token_row(e, mb_r, mb_cols, y_modes, coeffs, coeff_probs, mb_skip_coeff, above);
	}
	free(above);
	return 0;
}

#ifdef WEBP_HAVE_PARALLEL_TOKENS
typedef struct {
	EncBoolEncoder* writers;
	unsigned partitions;
	unsigned workers;
	uint32_t cols, rows;
	const uint8_t* y_modes;
	const int16_t* coeffs;
	const uint8_t (*probs)[8][3][num_dct_tokens - 1];
	const uint8_t* skip;
	uint8_t* above_rows;
} EncTokenJobs;

static int enc_partition_job(unsigned worker, void* context) {
	const EncTokenJobs* jobs = context;
	for (unsigned partition = worker; partition < jobs->partitions; partition += jobs->workers) {
		EncBoolEncoder* writer = &jobs->writers[partition];
		for (uint32_t r = partition; r < jobs->rows; r += jobs->partitions) {
			enc_token_row(writer, r, jobs->cols, jobs->y_modes, jobs->coeffs, jobs->probs, jobs->skip,
			              jobs->above_rows + (size_t)r * jobs->cols * 9u);
		}
		if (enc_bool_error(writer)) return -1;
	}
	return 0;
}

static uint8_t enc_partition_has_coeff(const int16_t* block, unsigned first) {
	for (unsigned i = first; i < 16; i++) {
		if (block[i]) return 1;
	}
	return 0;
}

static int enc_parallel_token_grid(EncTokenJobs* jobs, EncProfile* profile, uint8_t** storage) {
	const uint64_t prepare_start = enc_profile_start(profile != NULL);
	const size_t row_size = (size_t)jobs->cols * 9u;
	const size_t coeffs_per_mb = 16 + 16 * 16 + 4 * 16 + 4 * 16;
	uint8_t* rows = calloc(jobs->rows, row_size);
	if (!rows) {
		errno = ENOMEM;
		return -1;
	}
	size_t bounds[VP8_MAX_TOKEN_PARTITIONS] = {0};
	for (uint32_t r = 0; r < jobs->rows; r++) {
		const unsigned partition = vp8_token_partition_for_row(r, jobs->partitions);
		uint8_t* next = rows + (size_t)r * row_size;
		if (r + 1u < jobs->rows) {
			next += row_size;
			memcpy(next, next - row_size, row_size);
		}
		for (uint32_t c = 0; c < jobs->cols; c++) {
			const size_t mb = (size_t)r * jobs->cols + c;
			const int has_y2 = !jobs->y_modes || jobs->y_modes[mb] != VP8_B_PRED;
			const int16_t* coeff = jobs->coeffs + mb * coeffs_per_mb;
			const int skip = jobs->skip && jobs->skip[mb];
			if (!skip) {
				unsigned nonzero = 0;
				for (size_t i = 0; i < coeffs_per_mb; i++) nonzero += coeff[i] != 0;
				// At most 25 blocks with 16 two-bit zeros and one EOB each.
				// A nonzero can add at most 17 decisions; each costs at most 7 shifts.
				bounds[partition] += 7u * (25u * 33u + 17u * nonzero);
			}
			if (r + 1u == jobs->rows) continue;
			uint8_t* y = next + 4u * c;
			uint8_t* u = next + 4u * jobs->cols + 2u * c;
			uint8_t* v = u + 2u * jobs->cols;
			uint8_t* y2 = next + 8u * jobs->cols + c;
			if (has_y2) *y2 = skip ? 0 : enc_partition_has_coeff(coeff, 0);
			for (unsigned j = 0; j < 4; j++) y[j] = skip ? 0 : enc_partition_has_coeff(coeff + 16u * (13u + j), has_y2);
			for (unsigned j = 0; j < 2; j++) {
				u[j] = skip ? 0 : enc_partition_has_coeff(coeff + 16u * (19u + j), 0);
				v[j] = skip ? 0 : enc_partition_has_coeff(coeff + 16u * (23u + j), 0);
			}
		}
	}
	size_t total = 0;
	for (unsigned i = 0; i < jobs->partitions; i++) {
		bounds[i] = (bounds[i] + 7u) / 8u + 4u;
		total += (bounds[i] + 63u) & ~(size_t)63u;
	}
	*storage = malloc(total);
	if (!*storage) {
		free(rows);
		errno = ENOMEM;
		return -1;
	}
	size_t offset = 0;
	for (unsigned i = 0; i < jobs->partitions; i++) {
		enc_bool_init_bounded(&jobs->writers[i], *storage + offset, bounds[i]);
		offset += (bounds[i] + 63u) & ~(size_t)63u;
	}
	jobs->above_rows = rows;
	ENC_PROFILE_ADD(profile, token_prepare_ns, prepare_start);
	const uint64_t jobs_start = enc_profile_start(profile != NULL);
	const int rc = os_parallel_run(jobs->workers, enc_partition_job, jobs);
	ENC_PROFILE_ADD(profile, token_jobs_ns, jobs_start);
	if (profile) profile->token_workers = jobs->workers;
	free(rows);
	return rc;
}
#endif

void enc_vp8_compute_adaptive_coeff_probs(uint8_t out_probs[4][8][3][num_dct_tokens - 1],
							  uint32_t mb_cols,
							  uint32_t mb_rows,
							  const uint8_t* y_modes,
							  const int16_t* coeffs) {
	memcpy(out_probs, default_coeff_probs, sizeof(default_coeff_probs));

	uint32_t counts[4][8][3][num_dct_tokens - 1][2];
	memset(counts, 0, sizeof(counts));

	uint8_t* above_y = (uint8_t*)calloc((size_t)mb_cols * 4u, 1);
	uint8_t* above_u = (uint8_t*)calloc((size_t)mb_cols * 2u, 1);
	uint8_t* above_v = (uint8_t*)calloc((size_t)mb_cols * 2u, 1);
	uint8_t* above_y2 = (uint8_t*)calloc((size_t)mb_cols, 1);
	uint8_t left_y[4] = {0, 0, 0, 0};
	uint8_t left_u[2] = {0, 0};
	uint8_t left_v[2] = {0, 0};
	uint8_t left_y2_flag = 0;

	if (!above_y || !above_u || !above_v || !above_y2) {
		free(above_y);
		free(above_u);
		free(above_v);
		free(above_y2);
		return;
	}

	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);

	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		left_y[0] = left_y[1] = left_y[2] = left_y[3] = 0;
		left_u[0] = left_u[1] = 0;
		left_v[0] = left_v[1] = 0;
		left_y2_flag = 0;

		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			const size_t mb_index = (size_t)mb_r * (size_t)mb_cols + (size_t)mb_c;
			const int16_t* mb = coeffs + mb_index * coeffs_per_mb;

			int ymode = y_modes ? (int)y_modes[mb_index] : 0;
			int has_y2 = (ymode != (int)VP8_B_PRED);

			// Y2
			if (has_y2) {
				uint8_t left_has = left_y2_flag;
				uint8_t above_has = above_y2[mb_c];
				int has = count_block_coeff_prob_branches(counts, 1, 0, left_has, above_has, mb);
				above_y2[mb_c] = (uint8_t)has;
				left_y2_flag = (uint8_t)has;
			} else {
				// No Y2 coded (B_PRED): keep Y2 contexts unchanged.
			}

			// Y blocks.
			uint8_t y_has[4][4];
			for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;

			const int y_plane = has_y2 ? 0 : 3;
			const int first_coeff = has_y2 ? 1 : 0;

			const int16_t* y = mb + 16;
			for (int rr = 0; rr < 4; rr++) {
				for (int cc = 0; cc < 4; cc++) {
					uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_y[mb_c * 4u + (uint32_t)cc] : y_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(
					    counts, y_plane, first_coeff, left_has, above_has, y + (rr * 4 + cc) * 16);
					y_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 4; cc++) above_y[mb_c * 4u + (uint32_t)cc] = y_has[3][cc];
			for (int rr = 0; rr < 4; rr++) left_y[rr] = y_has[rr][3];

			// U blocks (2x2)
			uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
			const int16_t* u = y + (16 * 16);
			for (int rr = 0; rr < 2; rr++) {
				for (int cc = 0; cc < 2; cc++) {
					uint8_t left_has = (cc == 0) ? left_u[rr] : u_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_u[mb_c * 2u + (uint32_t)cc] : u_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(counts, 2, 0, left_has, above_has, u + (rr * 2 + cc) * 16);
					u_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 2; cc++) above_u[mb_c * 2u + (uint32_t)cc] = u_has[1][cc];
			for (int rr = 0; rr < 2; rr++) left_u[rr] = u_has[rr][1];

			// V blocks (2x2)
			uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
			const int16_t* v = u + (4 * 16);
			for (int rr = 0; rr < 2; rr++) {
				for (int cc = 0; cc < 2; cc++) {
					uint8_t left_has = (cc == 0) ? left_v[rr] : v_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_v[mb_c * 2u + (uint32_t)cc] : v_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(counts, 2, 0, left_has, above_has, v + (rr * 2 + cc) * 16);
					v_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 2; cc++) above_v[mb_c * 2u + (uint32_t)cc] = v_has[1][cc];
			for (int rr = 0; rr < 2; rr++) left_v[rr] = v_has[rr][1];
		}
	}

	free(above_y);
	free(above_u);
	free(above_v);
	free(above_y2);

	// Decide updates per probability (net savings vs update signaling cost).
	// No hard minimum sample count: rely on the signaling-overhead cost check
	// (plus smoothing prior) to decide if an update is worth it.
	// Simple smoothing to avoid overfitting low-count symbols.
	// Treat the default probability as a weak prior of this total strength.
	uint32_t prior_strength = 64;
	{
		const char* s = getenv("ENC_ADAPTIVE_PRIOR_STRENGTH");
		if (s && *s) {
			char* end = NULL;
			long v = strtol(s, &end, 10);
			if (end && *end == '\0' && v > 0 && v <= 1000000) prior_strength = (uint32_t)v;
		}
	}
	uint32_t min_total = 0;
	{
		const char* s = getenv("ENC_ADAPTIVE_MIN_TOTAL");
		if (s && *s) {
			char* end = NULL;
			long v = strtol(s, &end, 10);
			if (end && *end == '\0' && v > 0 && v <= 1000000) min_total = (uint32_t)v;
		}
	}
	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 8; j++) {
			for (int k = 0; k < 3; k++) {
				for (int t = 0; t < (num_dct_tokens - 1); t++) {
					uint32_t left = counts[i][j][k][t][0];
					uint32_t right = counts[i][j][k][t][1];
					uint32_t total = left + right;
					if (min_total && total < min_total) continue;

					uint32_t oldp = (uint32_t)default_coeff_probs[i][j][k][t];
					uint32_t left_prior = (oldp * prior_strength + 128u) / 256u;
					uint32_t right_prior = prior_strength - left_prior;
					uint32_t total2 = total + prior_strength;
					uint32_t left2 = left + left_prior;
					uint32_t right2 = right + right_prior;
					uint32_t newp = (left2 * 256u + (total2 / 2u)) / total2;
					if (newp <= 0u) newp = 1u;
					if (newp >= 256u) newp = 255u;
					if (newp + 1u >= oldp && oldp + 1u >= newp) continue; // Ignore tiny changes.
					if (newp == oldp) continue;

					uint64_t old_cost = (uint64_t)left2 * (uint64_t)cost_prob_q8(oldp) +
					                    (uint64_t)right2 * (uint64_t)cost_prob_q8(256u - oldp);
					uint64_t new_cost = (uint64_t)left2 * (uint64_t)cost_prob_q8(newp) +
					                    (uint64_t)right2 * (uint64_t)cost_prob_q8(256u - newp);

					uint8_t up = coeff_update_probs[i][j][k][t];
					uint64_t delta_update_cost = (uint64_t)cost_bool_put_q8(up, 1) + (uint64_t)(8u * 256u) -
					                         (uint64_t)cost_bool_put_q8(up, 0);

					if (old_cost > new_cost + delta_update_cost) {
						out_probs[i][j][k][t] = (uint8_t)newp;
					}
				}
			}
		}
	}
}

static uint32_t adaptive2_prior_strength(int coeff_plane, int band, int ctx3) {
	// Deterministic, simple prior schedule:
	// - higher prior for higher bands (sparser statistics)
	// - slightly higher prior for chroma/Y2 planes
	// - slightly higher prior for larger contexts
	uint32_t base = 16;
	if (band >= 6) base = 96;
	else if (band >= 3) base = 48;
	base += (uint32_t)ctx3 * 16u;
	if (coeff_plane == 2) base += 16u; // chroma
	if (coeff_plane == 1) base += 16u; // Y2
	return base;
}

static uint32_t adaptive2_min_total(int band) {
	if (band >= 6) return 32;
	if (band >= 3) return 16;
	return 8;
}

void enc_vp8_compute_adaptive_coeff_probs2(uint8_t out_probs[4][8][3][num_dct_tokens - 1],
							   uint32_t mb_cols,
							   uint32_t mb_rows,
							   const uint8_t* y_modes,
							   const int16_t* coeffs) {
	memcpy(out_probs, default_coeff_probs, sizeof(default_coeff_probs));

	uint32_t counts[4][8][3][num_dct_tokens - 1][2];
	memset(counts, 0, sizeof(counts));

	uint8_t* above_y = (uint8_t*)calloc((size_t)mb_cols * 4u, 1);
	uint8_t* above_u = (uint8_t*)calloc((size_t)mb_cols * 2u, 1);
	uint8_t* above_v = (uint8_t*)calloc((size_t)mb_cols * 2u, 1);
	uint8_t* above_y2 = (uint8_t*)calloc((size_t)mb_cols, 1);
	uint8_t left_y[4] = {0, 0, 0, 0};
	uint8_t left_u[2] = {0, 0};
	uint8_t left_v[2] = {0, 0};
	uint8_t left_y2_flag = 0;

	if (!above_y || !above_u || !above_v || !above_y2) {
		free(above_y);
		free(above_u);
		free(above_v);
		free(above_y2);
		return;
	}

	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);

	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		left_y[0] = left_y[1] = left_y[2] = left_y[3] = 0;
		left_u[0] = left_u[1] = 0;
		left_v[0] = left_v[1] = 0;
		left_y2_flag = 0;

		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			const size_t mb_index = (size_t)mb_r * (size_t)mb_cols + (size_t)mb_c;
			const int16_t* mb = coeffs + mb_index * coeffs_per_mb;

			int ymode = y_modes ? (int)y_modes[mb_index] : 0;
			int has_y2 = (ymode != (int)VP8_B_PRED);

			// Y2
			if (has_y2) {
				uint8_t left_has = left_y2_flag;
				uint8_t above_has = above_y2[mb_c];
				int has = count_block_coeff_prob_branches(counts, 1, 0, left_has, above_has, mb);
				above_y2[mb_c] = (uint8_t)has;
				left_y2_flag = (uint8_t)has;
			} else {
				// No Y2 coded (B_PRED): keep Y2 contexts unchanged.
			}

			// Y blocks.
			uint8_t y_has[4][4];
			for (int rr = 0; rr < 4; rr++) for (int cc = 0; cc < 4; cc++) y_has[rr][cc] = 0;

			const int y_plane = has_y2 ? 0 : 3;
			const int first_coeff = has_y2 ? 1 : 0;

			const int16_t* y = mb + 16;
			for (int rr = 0; rr < 4; rr++) {
				for (int cc = 0; cc < 4; cc++) {
					uint8_t left_has = (cc == 0) ? left_y[rr] : y_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_y[mb_c * 4u + (uint32_t)cc] : y_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(
					    counts, y_plane, first_coeff, left_has, above_has, y + (rr * 4 + cc) * 16);
					y_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 4; cc++) above_y[mb_c * 4u + (uint32_t)cc] = y_has[3][cc];
			for (int rr = 0; rr < 4; rr++) left_y[rr] = y_has[rr][3];

			// U blocks (2x2)
			uint8_t u_has[2][2] = {{0, 0}, {0, 0}};
			const int16_t* u = y + (16 * 16);
			for (int rr = 0; rr < 2; rr++) {
				for (int cc = 0; cc < 2; cc++) {
					uint8_t left_has = (cc == 0) ? left_u[rr] : u_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_u[mb_c * 2u + (uint32_t)cc] : u_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(counts, 2, 0, left_has, above_has, u + (rr * 2 + cc) * 16);
					u_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 2; cc++) above_u[mb_c * 2u + (uint32_t)cc] = u_has[1][cc];
			for (int rr = 0; rr < 2; rr++) left_u[rr] = u_has[rr][1];

			// V blocks (2x2)
			uint8_t v_has[2][2] = {{0, 0}, {0, 0}};
			const int16_t* v = u + (4 * 16);
			for (int rr = 0; rr < 2; rr++) {
				for (int cc = 0; cc < 2; cc++) {
					uint8_t left_has = (cc == 0) ? left_v[rr] : v_has[rr][cc - 1];
					uint8_t above_has = (rr == 0) ? above_v[mb_c * 2u + (uint32_t)cc] : v_has[rr - 1][cc];
					int has = count_block_coeff_prob_branches(counts, 2, 0, left_has, above_has, v + (rr * 2 + cc) * 16);
					v_has[rr][cc] = (uint8_t)has;
				}
			}
			for (int cc = 0; cc < 2; cc++) above_v[mb_c * 2u + (uint32_t)cc] = v_has[1][cc];
			for (int rr = 0; rr < 2; rr++) left_v[rr] = v_has[rr][1];
		}
	}

	free(above_y);
	free(above_u);
	free(above_v);
	free(above_y2);

	for (int i = 0; i < 4; i++) {
		for (int j = 0; j < 8; j++) {
			for (int k = 0; k < 3; k++) {
				for (int t = 0; t < (num_dct_tokens - 1); t++) {
					uint32_t left = counts[i][j][k][t][0];
					uint32_t right = counts[i][j][k][t][1];
					uint32_t total = left + right;
					if (total < adaptive2_min_total(j)) continue;

					uint32_t oldp = (uint32_t)default_coeff_probs[i][j][k][t];
					uint32_t prior_strength = adaptive2_prior_strength(i, j, k);
					uint32_t left_prior = (oldp * prior_strength + 128u) / 256u;

					uint32_t total2 = total + prior_strength;
					uint32_t left2 = left + left_prior;
					uint32_t newp = (left2 * 256u + (total2 / 2u)) / total2;
					if (newp <= 0u) newp = 1u;
					if (newp >= 256u) newp = 255u;
					if (newp + 1u >= oldp && oldp + 1u >= newp) continue;
					if (newp == oldp) continue;

					uint64_t old_cost = (uint64_t)left * (uint64_t)cost_prob_q8(oldp) +
					                    (uint64_t)right * (uint64_t)cost_prob_q8(256u - oldp);
					uint64_t new_cost = (uint64_t)left * (uint64_t)cost_prob_q8(newp) +
					                    (uint64_t)right * (uint64_t)cost_prob_q8(256u - newp);

					uint8_t up = coeff_update_probs[i][j][k][t];
					uint64_t delta_update_cost = (uint64_t)cost_bool_put_q8(up, 1) + (uint64_t)(8u * 256u) -
					                         (uint64_t)cost_bool_put_q8(up, 0);

					if (old_cost > new_cost + delta_update_cost) {
						out_probs[i][j][k][t] = (uint8_t)newp;
					}
				}
			}
		}
	}
}

int enc_vp8_build_keyframe_dc_coeffs(uint32_t width,
								uint32_t height,
								uint8_t q_index,
								int8_t y1_dc_delta_q,
								int8_t y2_dc_delta_q,
								int8_t y2_ac_delta_q,
								int8_t uv_dc_delta_q,
								int8_t uv_ac_delta_q,
								const int16_t* coeffs,
								size_t coeffs_count,
								uint8_t** out_payload,
								size_t* out_size) {
	return enc_vp8_build_keyframe_dc_coeffs_ex(width,
											height,
											q_index,
											y1_dc_delta_q,
											y2_dc_delta_q,
											y2_ac_delta_q,
											uv_dc_delta_q,
											uv_ac_delta_q,
											/*lf=*/NULL,
											coeffs,
											coeffs_count,
											out_payload,
											out_size);
}

int enc_vp8_build_keyframe_dc_coeffs_ex(uint32_t width,
								   uint32_t height,
								   uint8_t q_index,
								   int8_t y1_dc_delta_q,
								   int8_t y2_dc_delta_q,
								   int8_t y2_ac_delta_q,
								   int8_t uv_dc_delta_q,
								   int8_t uv_ac_delta_q,
								   const EncVp8LoopFilterParams* lf,
								   const int16_t* coeffs,
								   size_t coeffs_count,
								   uint8_t** out_payload,
								   size_t* out_size) {
	return enc_vp8_build_keyframe_i16_coeffs_ex(width,
											height,
											q_index,
											y1_dc_delta_q,
											y2_dc_delta_q,
											y2_ac_delta_q,
											uv_dc_delta_q,
											uv_ac_delta_q,
											/*y_modes=*/NULL,
											/*uv_modes=*/NULL,
											lf,
											coeffs,
											coeffs_count,
											out_payload,
											out_size);
}

int enc_vp8_build_keyframe_i16_coeffs(uint32_t width,
								 uint32_t height,
								 uint8_t q_index,
								 int8_t y1_dc_delta_q,
								 int8_t y2_dc_delta_q,
								 int8_t y2_ac_delta_q,
								 int8_t uv_dc_delta_q,
								 int8_t uv_ac_delta_q,
								 const uint8_t* y_modes,
								 const uint8_t* uv_modes,
								 const int16_t* coeffs,
								 size_t coeffs_count,
								 uint8_t** out_payload,
								 size_t* out_size) {
	return enc_vp8_build_keyframe_i16_coeffs_ex(width,
											height,
											q_index,
											y1_dc_delta_q,
											y2_dc_delta_q,
											y2_ac_delta_q,
											uv_dc_delta_q,
											uv_ac_delta_q,
											y_modes,
											uv_modes,
											/*lf=*/NULL,
											coeffs,
											coeffs_count,
											out_payload,
											out_size);
}

int enc_vp8_build_keyframe_i16_coeffs_ex(uint32_t width,
									uint32_t height,
									uint8_t q_index,
									int8_t y1_dc_delta_q,
									int8_t y2_dc_delta_q,
									int8_t y2_ac_delta_q,
									int8_t uv_dc_delta_q,
									int8_t uv_ac_delta_q,
									const uint8_t* y_modes,
									const uint8_t* uv_modes,
									const EncVp8LoopFilterParams* lf,
									const int16_t* coeffs,
									size_t coeffs_count,
									uint8_t** out_payload,
									size_t* out_size) {
	return enc_vp8_build_keyframe_intra_coeffs_ex(width,
												height,
												q_index,
												y1_dc_delta_q,
												y2_dc_delta_q,
												y2_ac_delta_q,
												uv_dc_delta_q,
												uv_ac_delta_q,
									/*enable_mb_skip=*/0,
												y_modes,
												uv_modes,
												/*b_modes=*/NULL,
												lf,
												coeffs,
												coeffs_count,
												out_payload,
												out_size);
}

int enc_vp8_build_keyframe_intra_coeffs(uint32_t width,
								   uint32_t height,
								   uint8_t q_index,
								   int8_t y1_dc_delta_q,
								   int8_t y2_dc_delta_q,
								   int8_t y2_ac_delta_q,
								   int8_t uv_dc_delta_q,
								   int8_t uv_ac_delta_q,
								   const uint8_t* y_modes,
								   const uint8_t* uv_modes,
								   const uint8_t* b_modes,
								   const int16_t* coeffs,
								   size_t coeffs_count,
								   uint8_t** out_payload,
								   size_t* out_size) {
	return enc_vp8_build_keyframe_intra_coeffs_ex(width,
											height,
											q_index,
											y1_dc_delta_q,
											y2_dc_delta_q,
											y2_ac_delta_q,
											uv_dc_delta_q,
											uv_ac_delta_q,
									/*enable_mb_skip=*/0,
											y_modes,
											uv_modes,
											b_modes,
											/*lf=*/NULL,
											coeffs,
											coeffs_count,
											out_payload,
											out_size);
}

int enc_vp8_build_keyframe_intra_coeffs_ex(uint32_t width,
									  uint32_t height,
									  uint8_t q_index,
									  int8_t y1_dc_delta_q,
									  int8_t y2_dc_delta_q,
									  int8_t y2_ac_delta_q,
									  int8_t uv_dc_delta_q,
									  int8_t uv_ac_delta_q,
							  int enable_mb_skip,
									  const uint8_t* y_modes,
									  const uint8_t* uv_modes,
									  const uint8_t* b_modes,
									  const EncVp8LoopFilterParams* lf,
									  const int16_t* coeffs,
									  size_t coeffs_count,
									  uint8_t** out_payload,
									  size_t* out_size) {
	return enc_vp8_build_keyframe_intra_coeffs_ex_probs(width, height, q_index,
	                                                  y1_dc_delta_q, y2_dc_delta_q, y2_ac_delta_q,
	                                                  uv_dc_delta_q, uv_ac_delta_q, enable_mb_skip,
	                                                  y_modes, uv_modes, b_modes, lf,
	                                                  ENC_VP8_TOKEN_PROBS_DEFAULT, NULL, 1, ENC_TOKEN_SERIAL, coeffs,
	                                                  coeffs_count, NULL, out_payload, out_size);
}

int enc_vp8_build_keyframe_intra_coeffs_ex_probs(uint32_t width,
										  uint32_t height,
										  uint8_t q_index,
										  int8_t y1_dc_delta_q,
										  int8_t y2_dc_delta_q,
										  int8_t y2_ac_delta_q,
										  int8_t uv_dc_delta_q,
										  int8_t uv_ac_delta_q,
							  int enable_mb_skip,
										  const uint8_t* y_modes,
										  const uint8_t* uv_modes,
										  const uint8_t* b_modes,
										  const EncVp8LoopFilterParams* lf,
										  EncVp8TokenProbsMode probs_mode,
										  const EncVp8Segmentation* segmentation,
										  unsigned token_partitions,
										  EncTokenSchedule schedule,
										  const int16_t* coeffs,
										  size_t coeffs_count,
										  EncProfile* profile,
										  uint8_t** out_payload,
										  size_t* out_size) {
	if (!out_payload || !out_size) {
		errno = EINVAL;
		return -1;
	}
	*out_payload = NULL;
	*out_size = 0;
	if (!coeffs || !vp8_token_partition_count_valid(token_partitions) ||
	    (schedule != ENC_TOKEN_SERIAL && schedule != ENC_TOKEN_PARALLEL && schedule != ENC_TOKEN_AUTO) ||
	    (schedule != ENC_TOKEN_SERIAL && token_partitions == 1)) {
		errno = EINVAL;
		return -1;
	}
#ifndef WEBP_HAVE_PARALLEL_TOKENS
	if (schedule == ENC_TOKEN_PARALLEL) {
		errno = ENOTSUP;
		return -1;
	}
#endif

	uint32_t mb_cols = 0, mb_rows = 0;
	if (enc_vp8_mb_grid(width, height, &mb_cols, &mb_rows) != 0) return -1;
	uint64_t mb_total64 = (uint64_t)mb_cols * (uint64_t)mb_rows;
	if (mb_total64 == 0 || mb_total64 > (1u << 20)) {
		errno = EOVERFLOW;
		return -1;
	}
	uint32_t mb_total = (uint32_t)mb_total64;

	const size_t coeffs_per_mb = 16 + (16 * 16) + (4 * 16) + (4 * 16);
	if (coeffs_count != (size_t)mb_total * coeffs_per_mb ||
	    !enc_vp8_segmentation_valid(segmentation, mb_total)) {
		errno = EINVAL;
		return -1;
	}

	uint8_t* mb_skip_coeff = NULL;
	uint8_t prob_skip_false = 255;
	if (enable_mb_skip) {
		mb_skip_coeff = (uint8_t*)malloc((size_t)mb_total);
		if (!mb_skip_coeff) {
			errno = ENOMEM;
			return -1;
		}
		uint32_t non_skipped = 0;
		for (uint32_t mb_i = 0; mb_i < mb_total; mb_i++) {
			const int16_t* mb = coeffs + (size_t)mb_i * coeffs_per_mb;
			const int any = enc_vp8_mb_has_coeffs(mb);
			mb_skip_coeff[mb_i] = any ? 0u : 1u;
			if (any) non_skipped++;
		}
		uint32_t total = mb_total;
		uint32_t num = non_skipped * 256u + (total / 2u);
		uint32_t p = (total ? (num / total) : 255u);
		if (p <= 0u) p = 1u;
		if (p >= 256u) p = 255u;
		prob_skip_false = (uint8_t)p;
	}

	uint8_t coeff_probs[4][8][3][num_dct_tokens - 1];
	const uint8_t (*prob_override)[8][3][num_dct_tokens - 1] = NULL;
	const uint64_t probs_start = enc_profile_start(profile != NULL);
	if (probs_mode != ENC_VP8_TOKEN_PROBS_DEFAULT) {
		if (probs_mode == ENC_VP8_TOKEN_PROBS_ADAPTIVE2) {
			enc_vp8_compute_adaptive_coeff_probs2(coeff_probs, mb_cols, mb_rows, y_modes, coeffs);
		} else {
			enc_vp8_compute_adaptive_coeff_probs(coeff_probs, mb_cols, mb_rows, y_modes, coeffs);
		}
		prob_override = (const uint8_t (*)[8][3][num_dct_tokens - 1])coeff_probs;
	}
	ENC_PROFILE_ADD(profile, final_probs_ns, probs_start);
	if (profile && profile->pass_mbs && prob_override) {
		const uint8_t* first = (const uint8_t*)profile->first_probs;
		const uint8_t* final = (const uint8_t*)coeff_probs;
		for (size_t i = 0; i < sizeof(coeff_probs); i++) profile->changed_probs += first[i] != final[i];
	}

	const uint64_t header_start = enc_profile_start(profile != NULL);
	EncBoolEncoder p0;
	enc_bool_init(&p0);
	enc_part0_for_grid(&p0,
	                   mb_cols,
	                   mb_rows,
	                   q_index,
	                   y1_dc_delta_q,
	                   y2_dc_delta_q,
	                   y2_ac_delta_q,
	                   uv_dc_delta_q,
	                   uv_ac_delta_q,
	                   mb_skip_coeff,
	                   prob_skip_false,
	                   y_modes,
	                   uv_modes,
	                   b_modes,
	                   lf,
	                   segmentation,
	                   token_partitions,
	                   prob_override);
	enc_bool_finish(&p0);
	ENC_PROFILE_ADD(profile, header_ns, header_start);
	if (enc_bool_error(&p0)) {
		enc_bool_free(&p0);
		free(mb_skip_coeff);
		errno = EINVAL;
		return -1;
	}
	const size_t p0_size = enc_bool_size(&p0);
	if (p0_size > 0x7FFFFu) {
		enc_bool_free(&p0);
		free(mb_skip_coeff);
		errno = EINVAL;
		return -1;
	}

	EncBoolEncoder tok[VP8_MAX_TOKEN_PARTITIONS];
	for (unsigned i = 0; i < token_partitions; i++) enc_bool_init(&tok[i]);
	uint8_t* parallel_storage = NULL;
	int rc = -1;
	const uint64_t token_start = enc_profile_start(profile != NULL);
	const uint8_t (*active_probs)[8][3][num_dct_tokens - 1] = prob_override ? prob_override : default_coeff_probs;
#ifdef WEBP_HAVE_PARALLEL_TOKENS
	if (schedule == ENC_TOKEN_PARALLEL || (schedule == ENC_TOKEN_AUTO && token_partitions >= 4u && mb_total >= 4096u)) {
		const unsigned workers = schedule == ENC_TOKEN_AUTO ? 4u : token_partitions;
		EncTokenJobs jobs = {tok, token_partitions, workers, mb_cols, mb_rows, y_modes, coeffs,
		                     active_probs, mb_skip_coeff, NULL};
		if (enc_parallel_token_grid(&jobs, profile, &parallel_storage) != 0) goto free_tokens;
	} else
#endif
	if (enc_tokens_for_grid(tok, token_partitions, mb_cols, mb_rows, y_modes, coeffs,
	                       active_probs, mb_skip_coeff) != 0) goto free_tokens;
	ENC_PROFILE_ADD(profile, token_ns, token_start);
	if (profile && profile->verify_replay) {
		EncTokenEdge top[1024] = {0};
		uint32_t range[VP8_MAX_TOKEN_PARTITIONS];
		uint64_t progress[VP8_MAX_TOKEN_PARTITIONS] = {0};
		for (unsigned i = 0; i < token_partitions; i++) range[i] = 255;
		if (mb_cols > 1024) {
			errno = EINVAL;
			goto free_tokens;
		}
		for (unsigned r = 0; r < mb_rows; r++) {
			EncTokenEdge left = {0};
			const unsigned p = vp8_token_partition_for_row(r, token_partitions);
			for (unsigned c = 0; c < mb_cols; c++) {
				const size_t i = (size_t)r * mb_cols + c;
				const int16_t* mb = coeffs + i * coeffs_per_mb;
				if (!mb_skip_coeff || !mb_skip_coeff[i])
					progress[p] += enc_vp8_dry_run_keyframe_mb_token_bits_q8_probs(
					    y_modes[i], mb, active_probs, &left, &top[c], &range[p]);
				enc_vp8_commit_edges(&left, &top[c], mb, y_modes[i] != 4);
			}
		}
		for (unsigned p = 0; p < token_partitions; p++) {
			const uint64_t shifts = tok[p].size * 8u + 24u - (unsigned)tok[p].bit_count;
			if (range[p] != tok[p].range || progress[p] != shifts * 256 + cost_prob_q8(range[p]) - cost_prob_q8(255)) {
				errno = EINVAL;
				goto free_tokens;
			}
		}
	}
	const size_t uncompressed = 10;
	const size_t sizes_off = uncompressed + p0_size;
	size_t total = sizes_off + 3u * (token_partitions - 1u);
	for (unsigned i = 0; i < token_partitions; i++) {
		enc_bool_finish(&tok[i]);
		if (enc_bool_error(&tok[i])) {
			errno = EINVAL;
			goto free_tokens;
		}
		const size_t size = enc_bool_size(&tok[i]);
		if ((i + 1u < token_partitions && size > 0xFFFFFFu) || size > SIZE_MAX - total) {
			errno = EOVERFLOW;
			goto free_tokens;
		}
		total += size;
	}
	uint8_t* buf = (uint8_t*)malloc(total);
	if (!buf) {
		errno = ENOMEM;
		goto free_tokens;
	}

	write_vp8_frame_tag(&buf[0], (uint32_t)p0_size);
	write_keyframe_start_code_and_dims(&buf[3], (uint16_t)width, (uint16_t)height);
	memcpy(&buf[uncompressed], enc_bool_data(&p0), p0_size);
	size_t off = sizes_off + 3u * (token_partitions - 1u);
	for (unsigned i = 0; i < token_partitions; i++) {
		const size_t size = enc_bool_size(&tok[i]);
		if (i + 1u < token_partitions) write_u24le(buf + sizes_off + 3u * i, (uint32_t)size);
		memcpy(buf + off, enc_bool_data(&tok[i]), size);
		off += size;
	}
	*out_payload = buf;
	*out_size = total;
	rc = 0;

free_tokens:
	for (unsigned i = 0; i < token_partitions; i++) enc_bool_free(&tok[i]);
	free(parallel_storage);
	enc_bool_free(&p0);
	free(mb_skip_coeff);
	return rc;
}
