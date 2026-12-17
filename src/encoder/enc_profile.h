#pragma once

#include "../common/os.h"

typedef struct {
	uint64_t png_ns, yuv_ns, segmentation_ns, analysis_ns, assembly_ns, output_ns;
	uint64_t png_inflate_ns, png_unfilter_ns;
	uint64_t pass1_ns, pass2_ns, rdo_probs_ns, filter_ns;
	uint64_t final_probs_ns, header_ns, token_ns, token_prepare_ns, token_jobs_ns;
	uint64_t sampled_mbs, sample_uv_ns, sample_bpred_ns, sample_i16_ns;
	uint64_t sample_forward_ns, sample_dc_ns, sample_rate_ns, sample_trellis_ns;
	uint64_t token_workers;
	uint64_t candidates, pruned, skipped_modes, dc_changes, zero_blocks, early_blocks;
	uint64_t edit_trials, edits, edit_ns;
	uint64_t pass_mbs, changed_y, changed_uv, changed_coeffs, changed_b;
	uint64_t changed_probs, changed_boundaries;
	uint8_t first_probs[4][8][3][11];
	uint8_t* sampled_edges;
	int verify_replay;
} EncProfile;

static inline uint64_t enc_profile_start(int enabled) {
	return enabled ? os_monotonic_raw_ns() : 0;
}

#define ENC_PROFILE_ADD(profile, field, start) \
	do { if (profile) (profile)->field += os_monotonic_raw_ns() - (start); } while (0)
