#include "vp8_loopfilter.h"
#include "../arch/vp8_loopfilter.h"
#include "../vp8/vp8_lf_edges.h"

#include <errno.h>
#include <stddef.h>

static void filter_mb_v_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold,
                            int size_blocks) {
#if defined(ARCH_VP8_LOOPFILTER)
	arch_vp8_filter_mb_v_edge(src_q0, stride, edge_limit, interior_limit, hev_threshold, 8 * size_blocks);
	return;
#endif
	for (int i = 0; i < 8 * size_blocks; i++) {
		if (vp8_lf_normal_threshold(src_q0, 1, edge_limit, interior_limit)) {
			if (vp8_lf_high_edge_variance(src_q0, 1, hev_threshold))
				vp8_lf_filter_common(src_q0, 1, 1);
			else
				vp8_lf_filter_mb_edge(src_q0, 1);
		}
		src_q0 += stride;
	}
}

static void filter_subblock_v_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold,
                                  int size_blocks) {
#if defined(ARCH_VP8_LOOPFILTER)
	arch_vp8_filter_subblock_v_edge(src_q0, stride, edge_limit, interior_limit, hev_threshold, 8 * size_blocks);
	return;
#endif
	for (int i = 0; i < 8 * size_blocks; i++) {
		if (vp8_lf_normal_threshold(src_q0, 1, edge_limit, interior_limit)) {
			vp8_lf_filter_common(src_q0, 1, vp8_lf_high_edge_variance(src_q0, 1, hev_threshold));
		}
		src_q0 += stride;
	}
}

static void filter_mb_h_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold,
                            int size_blocks) {
#if defined(ARCH_VP8_LOOPFILTER)
	if (size_blocks == 2) {
		arch_vp8_filter_mb_h_edge(src_q0, stride, edge_limit, interior_limit, hev_threshold);
		return;
	}
	if (size_blocks == 1) {
		arch_vp8_filter_mb_h_edge8(src_q0, stride, edge_limit, interior_limit, hev_threshold);
		return;
	}
#endif
	for (int i = 0; i < 8 * size_blocks; i++) {
		if (vp8_lf_normal_threshold(src_q0, stride, edge_limit, interior_limit)) {
			if (vp8_lf_high_edge_variance(src_q0, stride, hev_threshold))
				vp8_lf_filter_common(src_q0, stride, 1);
			else
				vp8_lf_filter_mb_edge(src_q0, stride);
		}
		src_q0 += 1;
	}
}

static void filter_subblock_h_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold,
                                  int size_blocks) {
#if defined(ARCH_VP8_LOOPFILTER)
	if (size_blocks == 2) {
		arch_vp8_filter_subblock_h_edge(src_q0, stride, edge_limit, interior_limit, hev_threshold);
		return;
	}
	if (size_blocks == 1) {
		arch_vp8_filter_subblock_h_edge8(src_q0, stride, edge_limit, interior_limit, hev_threshold);
		return;
	}
#endif
	for (int i = 0; i < 8 * size_blocks; i++) {
		if (vp8_lf_normal_threshold(src_q0, stride, edge_limit, interior_limit)) {
			vp8_lf_filter_common(src_q0, stride, vp8_lf_high_edge_variance(src_q0, stride, hev_threshold));
		}
		src_q0 += 1;
	}
}

static void filter_v_edge_simple(uint8_t* src_q0, int stride, int filter_limit) {
#if defined(ARCH_VP8_LOOPFILTER)
	arch_vp8_filter_v_edge_simple(src_q0, stride, filter_limit);
#else
	for (int i = 0; i < 16; i++) {
		if (vp8_lf_simple_threshold(src_q0, 1, filter_limit)) vp8_lf_filter_common(src_q0, 1, 1);
		src_q0 += stride;
	}
#endif
}

static void filter_h_edge_simple(uint8_t* src_q0, int stride, int filter_limit) {
#if defined(ARCH_VP8_LOOPFILTER)
	arch_vp8_filter_h_edge_simple(src_q0, stride, filter_limit);
#else
	for (int i = 0; i < 16; i++) {
		if (vp8_lf_simple_threshold(src_q0, stride, filter_limit)) vp8_lf_filter_common(src_q0, stride, 1);
		src_q0 += 1;
	}
#endif
}

static void calc_params_keyframe(const Vp8DecodedFrame* decoded, uint32_t mb, int* edge_limit, int* interior_limit,
                                 int* hev_threshold) {
	int level = (int)decoded->lf_level;
	if (decoded->segmentation_enabled) {
		uint32_t seg = (uint32_t)(decoded->segment_id[mb] & 3u);
		int seg_adj = (int)decoded->seg_lf_level[seg];
		level = decoded->segmentation_abs ? seg_adj : (level + seg_adj);
	}
	if (level < 0) level = 0;
	if (level > 63) level = 63;

	if (decoded->lf_delta_enabled) {
		level += (int)decoded->lf_ref_delta[0];
		if (decoded->ymode[mb] == 4) level += (int)decoded->lf_mode_delta[0];
		if (level < 0) level = 0;
		if (level > 63) level = 63;
	}

	int ilim = level;
	if (decoded->lf_sharpness) {
		int sh = (int)decoded->lf_sharpness;
		ilim >>= (sh > 4) ? 2 : 1;
		int cap = 9 - sh;
		if (ilim > cap) ilim = cap;
	}
	if (ilim < 1) ilim = 1;

	int hev = (level >= 15) ? 1 : 0;
	if (level >= 40) hev++;

	*edge_limit = level;
	*interior_limit = ilim;
	*hev_threshold = hev;
}

#define LF_PROFILE_ADD(ns_field, calls_field, start_)         \
	do {                                                      \
		if (profile) {                                       \
			profile->ns_field += os_monotonic_raw_ns() - (start_); \
			profile->calls_field++;                         \
		}                                                     \
	} while (0)

static int vp8_loopfilter_apply_keyframe_internal(Yuv420Image* padded_img, const Vp8DecodedFrame* decoded,
                                                  Vp8LoopfilterProfile* profile, uint32_t first_row, uint32_t rows) {
	if (!padded_img || !decoded) {
		errno = EINVAL;
		return -1;
	}
	if (padded_img->width != decoded->mb_cols * 16u || padded_img->height != decoded->mb_rows * 16u) {
		errno = EINVAL;
		return -1;
	}
	if (first_row > decoded->mb_rows || rows > decoded->mb_rows - first_row) {
		errno = EINVAL;
		return -1;
	}
	if (decoded->lf_level == 0 && !decoded->segmentation_enabled && !decoded->lf_delta_enabled) {
		if (profile) profile->disabled_or_skipped_mbs = decoded->mb_total;
		return 0;
	}

	uint32_t mb_cols = decoded->mb_cols;
	int stride_y = (int)padded_img->stride_y;
	int stride_uv = (int)padded_img->stride_uv;
	int constant_params = !decoded->segmentation_enabled && !decoded->lf_delta_enabled;
	int base_edge_limit = 0, base_interior_limit = 0, base_hev_threshold = 0;
	if (constant_params) calc_params_keyframe(decoded, 0, &base_edge_limit, &base_interior_limit, &base_hev_threshold);

	for (uint32_t mb_r = first_row; mb_r < first_row + rows; mb_r++) {
		uint8_t* y_row = padded_img->y + (size_t)mb_r * 16u * padded_img->stride_y;
		uint8_t* u_row = padded_img->u + (size_t)mb_r * 8u * padded_img->stride_uv;
		uint8_t* v_row = padded_img->v + (size_t)mb_r * 8u * padded_img->stride_uv;
		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			uint32_t mb = mb_r * mb_cols + mb_c;

			int edge_limit = base_edge_limit, interior_limit = base_interior_limit, hev_threshold = base_hev_threshold;
			if (!constant_params) calc_params_keyframe(decoded, mb, &edge_limit, &interior_limit, &hev_threshold);
			if (edge_limit == 0) {
				if (profile) profile->disabled_or_skipped_mbs++;
				continue;
			}

			uint8_t* y = y_row + (size_t)mb_c * 16u;
			uint8_t* u = u_row + (size_t)mb_c * 8u;
			uint8_t* v = v_row + (size_t)mb_c * 8u;

			int filter_subblocks = (decoded->has_coeff && decoded->has_coeff[mb]) || decoded->ymode[mb] == 4;

			if (decoded->lf_use_simple) {
				int mb_limit = (edge_limit + 2) * 2 + interior_limit;
				int b_limit = edge_limit * 2 + interior_limit;

				if (mb_c) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_v_edge_simple(y, stride_y, mb_limit);
					LF_PROFILE_ADD(simple_vertical_mb_luma_ns, simple_vertical_mb_luma_calls, t0);
				}
				if (filter_subblocks) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_v_edge_simple(y + 4, stride_y, b_limit);
					LF_PROFILE_ADD(simple_vertical_sub_luma_ns, simple_vertical_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_v_edge_simple(y + 8, stride_y, b_limit);
					LF_PROFILE_ADD(simple_vertical_sub_luma_ns, simple_vertical_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_v_edge_simple(y + 12, stride_y, b_limit);
					LF_PROFILE_ADD(simple_vertical_sub_luma_ns, simple_vertical_sub_luma_calls, t0);
				}

				if (mb_r) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_h_edge_simple(y, stride_y, mb_limit);
					LF_PROFILE_ADD(simple_horizontal_mb_luma_ns, simple_horizontal_mb_luma_calls, t0);
				}
				if (filter_subblocks) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_h_edge_simple(y + 4 * padded_img->stride_y, stride_y, b_limit);
					LF_PROFILE_ADD(simple_horizontal_sub_luma_ns, simple_horizontal_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_h_edge_simple(y + 8 * padded_img->stride_y, stride_y, b_limit);
					LF_PROFILE_ADD(simple_horizontal_sub_luma_ns, simple_horizontal_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_h_edge_simple(y + 12 * padded_img->stride_y, stride_y, b_limit);
					LF_PROFILE_ADD(simple_horizontal_sub_luma_ns, simple_horizontal_sub_luma_calls, t0);
				}
			} else {
				int mb_edge_limit = edge_limit + 2;
				if (mb_c) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_v_edge(y, stride_y, mb_edge_limit, interior_limit, hev_threshold, 2);
					LF_PROFILE_ADD(normal_vertical_mb_luma_ns, normal_vertical_mb_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_v_edge(u, stride_uv, mb_edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_vertical_mb_chroma_ns, normal_vertical_mb_chroma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_v_edge(v, stride_uv, mb_edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_vertical_mb_chroma_ns, normal_vertical_mb_chroma_calls, t0);
				}

				if (filter_subblocks) {
#if defined(ARCH_VP8_LOOPFILTER)
					if (!profile) {
						arch_vp8_filter_subblock_v_luma(y, stride_y, edge_limit, interior_limit, hev_threshold);
					} else
#endif
					{
						for (int x = 4; x < 16; x += 4) {
							uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
							filter_subblock_v_edge(y + x, stride_y, edge_limit, interior_limit, hev_threshold, 2);
							LF_PROFILE_ADD(normal_vertical_sub_luma_ns, normal_vertical_sub_luma_calls, t0);
						}
					}
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_v_edge(u + 4, stride_uv, edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_vertical_sub_chroma_ns, normal_vertical_sub_chroma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_v_edge(v + 4, stride_uv, edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_vertical_sub_chroma_ns, normal_vertical_sub_chroma_calls, t0);
				}

				if (mb_r) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_h_edge(y, stride_y, mb_edge_limit, interior_limit, hev_threshold, 2);
					LF_PROFILE_ADD(normal_horizontal_mb_luma_ns, normal_horizontal_mb_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_h_edge(u, stride_uv, mb_edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_horizontal_mb_chroma_ns, normal_horizontal_mb_chroma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_mb_h_edge(v, stride_uv, mb_edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_horizontal_mb_chroma_ns, normal_horizontal_mb_chroma_calls, t0);
				}

				if (filter_subblocks) {
					uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_h_edge(y + 4 * padded_img->stride_y, stride_y, edge_limit, interior_limit, hev_threshold, 2);
					LF_PROFILE_ADD(normal_horizontal_sub_luma_ns, normal_horizontal_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_h_edge(y + 8 * padded_img->stride_y, stride_y, edge_limit, interior_limit, hev_threshold, 2);
					LF_PROFILE_ADD(normal_horizontal_sub_luma_ns, normal_horizontal_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_h_edge(y + 12 * padded_img->stride_y, stride_y, edge_limit, interior_limit, hev_threshold, 2);
					LF_PROFILE_ADD(normal_horizontal_sub_luma_ns, normal_horizontal_sub_luma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_h_edge(u + 4 * padded_img->stride_uv, stride_uv, edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_horizontal_sub_chroma_ns, normal_horizontal_sub_chroma_calls, t0);
					t0 = profile ? os_monotonic_raw_ns() : 0;
					filter_subblock_h_edge(v + 4 * padded_img->stride_uv, stride_uv, edge_limit, interior_limit, hev_threshold, 1);
					LF_PROFILE_ADD(normal_horizontal_sub_chroma_ns, normal_horizontal_sub_chroma_calls, t0);
				}
			}
		}
	}

	return 0;
}

#undef LF_PROFILE_ADD

static void loopfilter_profile_zero(Vp8LoopfilterProfile* profile) {
	if (!profile) return;
	volatile uint64_t* p = (volatile uint64_t*)(void*)profile;
	for (size_t i = 0; i < sizeof(*profile) / sizeof(uint64_t); i++) p[i] = 0;
}

int vp8_loopfilter_apply_keyframe(Yuv420Image* padded_img, const Vp8DecodedFrame* decoded) {
	return vp8_loopfilter_apply_keyframe_internal(padded_img, decoded, NULL, 0, decoded ? decoded->mb_rows : 0);
}

int vp8_loopfilter_apply_keyframe_profiled(Yuv420Image* padded_img, const Vp8DecodedFrame* decoded,
                                           Vp8LoopfilterProfile* profile) {
	loopfilter_profile_zero(profile);
	return vp8_loopfilter_apply_keyframe_internal(padded_img, decoded, profile, 0, decoded ? decoded->mb_rows : 0);
}

int vp8_loopfilter_apply_row(Yuv420Image* padded_img, const Vp8DecodedFrame* decoded, uint32_t row) {
	return vp8_loopfilter_apply_keyframe_internal(padded_img, decoded, NULL, row, 1);
}
