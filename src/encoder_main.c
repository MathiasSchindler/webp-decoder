#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "common/fmt.h"
#include "encoder/enc_png.h"
#include "encoder/enc_quant.h"
#include "encoder/enc_riff.h"
#include "encoder/enc_rgb_to_yuv.h"
#include "encoder/enc_vp8_tokens.h"
#include "encoder/enc_loopfilter.h"
#include "encoder/enc_recon.h"
#include "vp8/vp8_partitions.h"

typedef enum {
	ENC_MODE_BPRED = 0,
	ENC_MODE_BPRED_RDO = 1,
	ENC_MODE_I16 = 2,
	ENC_MODE_DC = 3,
} EncMode;

static void usage(const char* argv0) {
	fmt_write_str(OS_STDERR, "Usage: ");
	fmt_write_str(OS_STDERR, argv0);
	fmt_write_str(OS_STDERR, " [--q <0..100>] [--mode <bpred|bpred-rdo|i16|dc>] [--partitions <1|2|4|8>] [--loopfilter|--no-loopfilter|--loopfilter-auto] [--segmentation] [--token-probs <default|adaptive|adaptive2>] [--mb-skip] [--bpred-rdo-lambda-mul N] [--bpred-rdo-lambda-div N] [--bpred-rdo-rate <proxy|entropy|dry-run>] [--bpred-rdo-signal <proxy|entropy>] [--bpred-rdo-quant <default|ac-deadzone>] [--bpred-rdo-ac-deadzone N] [--bpred-rdo-qscale-y-ac N] [--bpred-rdo-qscale-uv-ac N] [--bpred-rdo-satd-prune-k N] <in.png> <out.webp>\n"
	                 "\n"
	                 "Standalone VP8 keyframe (lossy) encoder producing a simple WebP container.\n"
	                 "\n"
	                 "Options:\n"
	                 "  --q <0..100>           Quality (mapped to VP8 qindex). Default: 75\n"
	                 "  --mode <bpred|bpred-rdo|i16|dc>  Intra mode strategy. Default: bpred-rdo\n"
	                 "  --partitions <1|2|4|8>  Number of VP8 token partitions. Default: 1\n"
	                 "  --loopfilter | --lf    Enable fixed quantizer-based deblocking\n"
	                 "  --no-loopfilter      Disable deblocking\n"
	                 "  --loopfilter-auto    Use edge SSE without the low-quality photo detail tie-breaker\n"
	                 "  --loopfilter-soft    Cap automatic deblocking at two thirds of the fixed level\n"
	                 "  --rdo-legacy         Use the previous two-pass defaults instead of automatic photo tuning\n"
	                 "  Automatic for bpred-rdo at q>0 with at least 262144 pixels and mean Y >= 64.\n"
	                 "  Photo tuning: single pass, fractional entropy costs, lambda 7, UV AC 100, detail segmentation.\n"
	                 "  Explicit RDO, segmentation, chroma, trellis or token-probability options start from legacy settings.\n"
	                 "  --segmentation       Enable variance-based quantization (bpred-rdo only)\n"
	                 "  --token-probs <default|adaptive|adaptive2>  Emit coefficient token prob updates. Default: adaptive\n"
	                 "  --mb-skip              Experimental: signal mb_skip_coeff and omit tokens for all-zero MBs\n"
	                 "  --bpred-rdo-lambda-mul N  Tune bpred-rdo: multiply lambda(qindex) by N (legacy 10)\n"
	                 "  --bpred-rdo-lambda-div N  Tune bpred-rdo: divide lambda(qindex) by N (default 1)\n"
	                 "  --bpred-rdo-rate <proxy|entropy|dry-run>  Tune bpred-rdo: rate estimator (default dry-run)\n"
	                 "  --bpred-rdo-signal <proxy|entropy>  Tune bpred-rdo: mode signaling cost model (legacy proxy)\n"
	                 "  --bpred-rdo-quant <default|ac-deadzone>  Tune bpred-rdo: quantization tweak (default ac-deadzone)\n"
	                 "  --bpred-rdo-ac-deadzone N  Tune bpred-rdo: AC deadzone threshold percent (default 70)\n"
	                 "  --bpred-rdo-qscale-y-dc N  Tune bpred-rdo: scale Y DC quant step percent (default 100)\n"
	                 "  --bpred-rdo-qscale-y-ac N  Tune bpred-rdo: scale Y AC quant step percent (default 100)\n"
	                 "  --bpred-rdo-qscale-uv-dc N  Tune bpred-rdo: scale UV DC quant step percent (default 100)\n"
	                 "  --bpred-rdo-qscale-uv-ac N  Tune bpred-rdo: scale UV AC quant step percent (legacy 130)\n"
	                 "  --bpred-rdo-satd-prune-k N  Tune bpred-rdo: keep best N 4x4 modes by SATD before full eval (default 0=off)\n");
	fmt_write_str(OS_STDERR, "  --trellis            Optimize selected B_PRED luma AC coefficients (dry-run only)\n");
	fmt_write_str(OS_STDERR, "  --trellis-i16        Try trellis on selected I16 luma AC (dry-run only)\n");
	fmt_write_str(OS_STDERR, "  --trellis-uv         Try trellis on selected chroma AC (dry-run only)\n");
	fmt_write_str(OS_STDERR, "  --trellis-fast       Skip trellis on blocks with fewer than two nonzero ACs\n");
	fmt_write_str(OS_STDERR, "  --rdo-reuse          Shortlist second-pass modes using first-pass decisions\n");
	fmt_write_str(OS_STDERR, "  --chroma-sharp       Try reconstruction-aware 4:2:0 chroma pre-emphasis\n");
	fmt_write_str(OS_STDERR, "  --segmentation-detail  Protect high-chroma-detail blocks when segmenting\n");
	fmt_write_str(OS_STDERR, "  --rdo-lookahead 2|4  Try two-block horizontal B_PRED lookahead\n");
	fmt_write_str(OS_STDERR, "  --rdo-shortlist-gap N  Try a SATD gap shortlist (1..200 percent)\n");
	fmt_write_str(OS_STDERR, "  --rdo-trace         Write sampled exhaustive B_PRED SATD and cost CSV to stderr\n");
	fmt_write_str(OS_STDERR, "  --rdo-single | --rdo-fast-first   Skip or simplify adaptive first-pass work\n"
	                         "  --rdo-fractional --rdo-contexts --rdo-step-lambda   Experimental RDO costs\n"
	                         "  --rdo-texture N     Luma texture weight (0..16, default 0)\n"
	                         "  --rdo-spatial --rdo-early-i16 --rdo-adaptive   Experimental search policies\n");
	fmt_write_str(OS_STDERR, "  --parallel-tokens    Write 2, 4, or 8 token partitions in parallel\n");
	fmt_write_str(OS_STDERR, "  --parallel-tokens-auto  Use up to four workers for large 4/8-partition frames\n");
	fmt_write_str(OS_STDERR, "  --profile            Write stage timings and sampled RDO times as CSV to stderr\n");
	fmt_write_str(OS_STDERR, "  --photo-trial NAME   One automatic-policy experiment (see encoder.md)\n"
	                         "    perceptual         Spectral luma, local rate weighting and chroma correction\n");
}

static void write_path_error(const char* path, const char* msg) {
	fmt_write_str(OS_STDERR, path);
	fmt_write_str(OS_STDERR, ": ");
	fmt_write_str(OS_STDERR, msg);
	fmt_write_str(OS_STDERR, " (errno=");
	fmt_write_i32(OS_STDERR, errno);
	fmt_write_str(OS_STDERR, ")\n");
}

static void print_profile(const EncProfile* p) {
	static const char* const names[] = {
		"png", "rgb_to_yuv", "segmentation", "analysis", "assemble", "write", "png_inflate", "png_unfilter",
		"rd_pass1", "rd_pass2", "rd_probabilities", "auto_filter",
		"final_probabilities", "partition_header", "tokens", "token_prepare", "token_jobs",
		"sample_uv", "sample_bpred", "sample_i16", "sample_forward_quant",
		"sample_dc_refine", "sample_coefficient_rate", "sample_trellis",
		"sample_edit",
		"sample_macroblocks", "parallel_jobs",
		"sample_candidates", "sample_pruned", "sample_skipped_modes", "sample_dc_changes", "sample_zero_blocks", "early_blocks",
		"pass_mbs", "changed_y", "changed_uv", "changed_coeffs", "changed_b",
		"changed_probs", "sample_changed_boundaries",
		"sample_edit_trials", "sample_edits",
	};
	const uint64_t values[] = {
		p->png_ns, p->yuv_ns, p->segmentation_ns, p->analysis_ns, p->assembly_ns, p->output_ns,
		p->png_inflate_ns, p->png_unfilter_ns,
		p->pass1_ns, p->pass2_ns, p->rdo_probs_ns, p->filter_ns,
		p->final_probs_ns, p->header_ns, p->token_ns, p->token_prepare_ns, p->token_jobs_ns,
		p->sample_uv_ns, p->sample_bpred_ns, p->sample_i16_ns, p->sample_forward_ns,
		p->sample_dc_ns, p->sample_rate_ns, p->sample_trellis_ns,
		p->edit_ns,
		p->sampled_mbs, p->token_workers,
		p->candidates, p->pruned, p->skipped_modes, p->dc_changes, p->zero_blocks, p->early_blocks,
		p->pass_mbs, p->changed_y, p->changed_uv, p->changed_coeffs, p->changed_b,
		p->changed_probs, p->changed_boundaries,
		p->edit_trials, p->edits,
	};
	fmt_write_str(OS_STDERR, "metric,unit,value\n");
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		fmt_write_str(OS_STDERR, names[i]);
		fmt_write_str(OS_STDERR, i < 25 ? ",ns," : ",count,");
		fmt_write_u64(OS_STDERR, values[i]);
		fmt_write_nl(OS_STDERR);
	}
}

static int parse_int(const char* s, int* out) {
	char* end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno == ERANGE || end == s || (end && *end)) return -1;
	if (v < -2147483647L || v > 2147483647L) return -1;
	*out = (int)v;
	return 0;
}

static int parse_mode(const char* s, EncMode* out) {
	if (strcmp(s, "bpred") == 0) {
		*out = ENC_MODE_BPRED;
		return 0;
	}
	if (strcmp(s, "bpred-rdo") == 0 || strcmp(s, "bpred_rdo") == 0) {
		*out = ENC_MODE_BPRED_RDO;
		return 0;
	}
	if (strcmp(s, "i16") == 0 || strcmp(s, "i16x16") == 0) {
		*out = ENC_MODE_I16;
		return 0;
	}
	if (strcmp(s, "dc") == 0 || strcmp(s, "dc_pred") == 0) {
		*out = ENC_MODE_DC;
		return 0;
	}
	return -1;
}

static int use_photo_search(const EncYuv420Image* yuv) {
	const uint64_t pixels = (uint64_t)yuv->width * yuv->height;
	if (pixels < 512u * 512u) return 0;
	// Preserve two-pass analysis for dark, low-contrast detail such as star fields.
	uint64_t sum = 0;
	for (uint32_t y = 0; y < yuv->height; y++) {
		const uint8_t* row = yuv->y + (size_t)y * yuv->y_stride;
		for (uint32_t x = 0; x < yuv->width; x++) sum += row[x];
	}
	return sum >= 64 * pixels;
}

static int has_photo_color(const EncYuv420Image* im) {
	// Retain normal deblocking when RMS chroma is within three levels of neutral.
	const unsigned w = (im->width + 1) / 2, h = (im->height + 1) / 2;
	const uint64_t limit = (uint64_t)w * h * 2 * 9;
	uint64_t energy = 0;
	for (unsigned y = 0; y < h; y++) {
		const size_t row = (size_t)y * im->uv_stride;
		for (unsigned x = 0; x < w; x++) {
			const int u = im->u[row + x] - 128, v = im->v[row + x] - 128;
			energy += u * u + v * v;
		}
		if (energy > limit) return 1;
	}
	return 0;
}

typedef enum { PHOTO_DUMP, PHOTO_DARK, PHOTO_DISTILLED, PHOTO_DIRECTIONAL, PHOTO_PAIR } PhotoDecision;
typedef enum {
	DIR_OFF, DIR_ORIGINAL, DIR_BALANCED, DIR_EDGES, DIR_PEAK, DIR_PAIR, DIR_TIGHT, DIR_RETAIN, DIR_RGB, DIR_BOUNDARY,
	DIR_SILHOUETTE
} DirectionalTrial;

static int photo_detail(const EncYuv420Image* im, PhotoDecision decision) {
	unsigned dark = 0, count = 0, brightness = 0, edges = 0, active = 0;
	uint64_t activity = 0;
	const int dump = decision == PHOTO_DUMP;
	if (dump) fmt_write_str(OS_STDERR, "x,y,activity,mean,gradient,direction,high,residual,chroma\n");
	for (unsigned y = 0; y < im->height; y += 16) {
		for (unsigned x = 0; x < im->width; x += 16) {
			const EncPhotoFeatures f = enc_photo_features(im, x, y);
			dark += f.mean < 64 && f.residual >= 2 && f.high <= f.gradient;
			active += f.gradient >= 4;
			edges += f.direction >= 80 && f.gradient >= 4 && f.high < f.gradient;
			activity += f.activity;
			brightness += f.mean;
			count++;
			if (dump) {
				const unsigned values[] = {x, y, f.activity, f.mean, f.gradient, f.direction, f.high, f.residual, f.chroma};
				for (unsigned i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
					if (i) fmt_write_str(OS_STDERR, ",");
					fmt_write_u32(OS_STDERR, values[i]);
				}
				fmt_write_nl(OS_STDERR);
			}
		}
	}
	if (decision == PHOTO_PAIR) return activity / count <= 39;
	// Ignore flat backgrounds but require support across at least 1/64 of the frame.
	if (decision == PHOTO_DIRECTIONAL) return edges * 64 >= count && edges * 6 >= active;
	return decision == PHOTO_DISTILLED ? brightness / count <= 82 : dark * 4 >= count;
}

int main(int argc, char** argv) {
	int quality = 75;
	int token_partitions = 1;
	EncTokenSchedule token_schedule = ENC_TOKEN_SERIAL;
	int enable_profile = 0;
	int loopfilter_override = -1;
	int enable_mb_skip = 0;
	int enable_segmentation = 0;
	int automatic_search = 1;
	const char* trial = NULL;
	int perceptual = 0;
	int smooth = 0, chroma_gate = 0, fitted_pair = 0, chroma_target = 0;
	DirectionalTrial directional = DIR_OFF;
	int classes = 2, iterations = 0, force = 0, guard = 0, dump = 0, distilled = 0, photo_lambda = 7;
	EncMode mode = ENC_MODE_BPRED_RDO;
	EncVp8TokenProbsMode token_probs_mode = ENC_VP8_TOKEN_PROBS_ADAPTIVE;
	int bpred_rdo_lambda_mul = 10;
	int bpred_rdo_lambda_div = 1;
	int bpred_rdo_rate_mode = 2;
	int bpred_rdo_signal_mode = 0;
	int bpred_rdo_quant_mode = 1;
	int bpred_rdo_ac_deadzone_pct = 70;
	int bpred_rdo_qscale_y_dc_pct = 100;
	int bpred_rdo_qscale_y_ac_pct = 100;
	int bpred_rdo_qscale_uv_dc_pct = 100;
	int bpred_rdo_qscale_uv_ac_pct = 130;
	int bpred_rdo_satd_prune_k = 0;
	int sharp_chroma = 0;
	int lookahead = 0;
	int shortlist_gap = 0;
	int trace_modes = 0;
	int ac_trellis = 0;
	int reuse_modes = 0;
	EncBpredRdoTuning tuning = {0};

	int argi = 1;
	while (argi < argc) {
		if (argi + 1 < argc && strcmp(argv[argi], "--q") == 0) {
			if (parse_int(argv[argi + 1], &quality) != 0 || quality < 0 || quality > 100) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--mode") == 0) {
			if (parse_mode(argv[argi + 1], &mode) != 0) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (strcmp(argv[argi], "--partitions") == 0) {
			if (argi + 1 >= argc || parse_int(argv[argi + 1], &token_partitions) != 0 ||
			    !vp8_token_partition_count_valid((unsigned)token_partitions)) {
				fmt_write_str(OS_STDERR, "error: --partitions must be 1, 2, 4, or 8\n");
				return 2;
			}
			argi += 2;
			continue;
		}
		if (strcmp(argv[argi], "--parallel-tokens") == 0) {
			token_schedule = ENC_TOKEN_PARALLEL;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--parallel-tokens-auto") == 0) {
			token_schedule = ENC_TOKEN_AUTO;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--profile") == 0) {
			enable_profile = 1;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--loopfilter") == 0 || strcmp(argv[argi], "--lf") == 0) {
			loopfilter_override = 1;
			argi += 1;
			continue;
		}
		if (strcmp(argv[argi], "--no-loopfilter") == 0) {
			loopfilter_override = 0;
			argi += 1;
			continue;
		}
		if (strcmp(argv[argi], "--loopfilter-auto") == 0) {
			loopfilter_override = 2;
			argi += 1;
			continue;
		}
		if (strcmp(argv[argi], "--loopfilter-soft") == 0) {
			loopfilter_override = 3;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--mb-skip") == 0) {
			enable_mb_skip = 1;
			argi += 1;
			continue;
		}
		if (strcmp(argv[argi], "--rdo-trace") == 0) {
			trace_modes = 1;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--photo-trial") == 0 && !trial && argi + 1 < argc) {
			trial = argv[argi + 1];
			argi += 2;
			continue;
		}
		// Manual tuning below retains its original defaults, independent of option order.
		if (argi < argc - 2) automatic_search = 0;
		if (strcmp(argv[argi], "--rdo-legacy") == 0) {
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--segmentation") == 0) {
			enable_segmentation = 1;
			argi += 1;
			continue;
		}
		if (strcmp(argv[argi], "--segmentation-detail") == 0) {
			enable_segmentation = 2;
			argi++;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--token-probs") == 0) {
			const char* s = argv[argi + 1];
			if (strcmp(s, "default") == 0) {
				token_probs_mode = ENC_VP8_TOKEN_PROBS_DEFAULT;
			} else if (strcmp(s, "adaptive") == 0) {
				token_probs_mode = ENC_VP8_TOKEN_PROBS_ADAPTIVE;
			} else if (strcmp(s, "adaptive2") == 0) {
				token_probs_mode = ENC_VP8_TOKEN_PROBS_ADAPTIVE2;
			} else {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-lambda-mul") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_lambda_mul) != 0 || bpred_rdo_lambda_mul <= 0) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-lambda-div") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_lambda_div) != 0 || bpred_rdo_lambda_div <= 0) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-rate") == 0) {
			const char* s = argv[argi + 1];
			if (strcmp(s, "proxy") == 0) {
				bpred_rdo_rate_mode = 0;
			} else if (strcmp(s, "entropy") == 0) {
				bpred_rdo_rate_mode = 1;
			} else if (strcmp(s, "dry-run") == 0 || strcmp(s, "dryrun") == 0) {
				bpred_rdo_rate_mode = 2;
			} else {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-signal") == 0) {
			const char* s = argv[argi + 1];
			if (strcmp(s, "proxy") == 0) {
				bpred_rdo_signal_mode = 0;
			} else if (strcmp(s, "entropy") == 0) {
				bpred_rdo_signal_mode = 1;
			} else {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-quant") == 0) {
			const char* s = argv[argi + 1];
			if (strcmp(s, "default") == 0) {
				bpred_rdo_quant_mode = 0;
			} else if (strcmp(s, "ac-deadzone") == 0 || strcmp(s, "ac_deadzone") == 0) {
				bpred_rdo_quant_mode = 1;
			} else {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-ac-deadzone") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_ac_deadzone_pct) != 0 || bpred_rdo_ac_deadzone_pct < 0 ||
			    bpred_rdo_ac_deadzone_pct > 99) {
				usage(argv[0]);
				return 2;
			}
			// Convenience: specifying a deadzone implies enabling the deadzone quantization.
			bpred_rdo_quant_mode = 1;
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-qscale-y-ac") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_qscale_y_ac_pct) != 0 || bpred_rdo_qscale_y_ac_pct <= 0 ||
			    bpred_rdo_qscale_y_ac_pct > 400) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-qscale-y-dc") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_qscale_y_dc_pct) != 0 || bpred_rdo_qscale_y_dc_pct <= 0 ||
			    bpred_rdo_qscale_y_dc_pct > 400) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-qscale-uv-ac") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_qscale_uv_ac_pct) != 0 || bpred_rdo_qscale_uv_ac_pct <= 0 ||
			    bpred_rdo_qscale_uv_ac_pct > 400) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-qscale-uv-dc") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_qscale_uv_dc_pct) != 0 || bpred_rdo_qscale_uv_dc_pct <= 0 ||
			    bpred_rdo_qscale_uv_dc_pct > 400) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--bpred-rdo-satd-prune-k") == 0) {
			if (parse_int(argv[argi + 1], &bpred_rdo_satd_prune_k) != 0 || bpred_rdo_satd_prune_k < 0 ||
			    bpred_rdo_satd_prune_k > 10) {
				usage(argv[0]);
				return 2;
			}
			argi += 2;
			continue;
		}
		if (strcmp(argv[argi], "--trellis") == 0) {
			ac_trellis |= ENC_TRELLIS_BPRED;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--chroma-sharp") == 0) {
			sharp_chroma = 1;
			argi++;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--rdo-lookahead") == 0) {
			if (parse_int(argv[argi + 1], &lookahead) != 0 || (lookahead != 2 && lookahead != 4)) {
				fmt_write_str(OS_STDERR, "error: --rdo-lookahead must be 2 or 4\n");
				return 2;
			}
			argi += 2;
			continue;
		}
		if (argi + 1 < argc && strcmp(argv[argi], "--rdo-shortlist-gap") == 0) {
			if (parse_int(argv[argi + 1], &shortlist_gap) != 0 || shortlist_gap < 1 || shortlist_gap > 200) {
				fmt_write_str(OS_STDERR, "error: --rdo-shortlist-gap must be from 1 to 200\n");
				return 2;
			}
			argi += 2;
			continue;
		}
		if (strcmp(argv[argi], "--trellis-i16") == 0) {
			ac_trellis |= ENC_TRELLIS_I16;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--trellis-uv") == 0) {
			ac_trellis |= ENC_TRELLIS_UV;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--trellis-fast") == 0) {
			ac_trellis |= ENC_TRELLIS_FAST;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--rdo-reuse") == 0) {
			reuse_modes = 1;
			argi++;
			continue;
		}
		if (strcmp(argv[argi], "--rdo-single") == 0) tuning.single_pass = 1;
		else if (strcmp(argv[argi], "--rdo-fast-first") == 0) tuning.fast_first = 1;
		else if (strcmp(argv[argi], "--rdo-fractional") == 0) tuning.fractional = 1;
		else if (strcmp(argv[argi], "--rdo-contexts") == 0) tuning.contexts = 1;
		else if (strcmp(argv[argi], "--rdo-step-lambda") == 0) tuning.step_lambda = 1;
		else if (strcmp(argv[argi], "--rdo-spatial") == 0) tuning.spatial = 1;
		else if (strcmp(argv[argi], "--rdo-early-i16") == 0) tuning.early_i16 = 1;
		else if (strcmp(argv[argi], "--rdo-adaptive") == 0) tuning.adaptive_search = 1;
		else if (strcmp(argv[argi], "--rdo-texture") == 0) {
			if (++argi >= argc || parse_int(argv[argi], &tuning.texture) != 0 ||
			    tuning.texture < 0 || tuning.texture > 16) {
				fmt_write_str(OS_STDERR, "error: --rdo-texture requires 0..16\n");
				return 2;
			}
		} else break;
		argi++;
	}

	if (argc - argi != 2) {
		usage(argv[0]);
		return 2;
	}
	if (token_schedule != ENC_TOKEN_SERIAL && token_partitions == 1) {
		fmt_write_str(OS_STDERR, "error: parallel token options require --partitions 2, 4, or 8\n");
		return 2;
	}
	if ((tuning.single_pass || tuning.fast_first || tuning.fractional || tuning.contexts ||
	     tuning.step_lambda || tuning.spatial || tuning.early_i16 || tuning.texture || tuning.adaptive_search) &&
	    (mode != ENC_MODE_BPRED_RDO || bpred_rdo_rate_mode != 2 || lookahead ||
	     (trace_modes && (tuning.fast_first || tuning.adaptive_search || tuning.early_i16 || tuning.texture)) ||
	     ac_trellis || reuse_modes || shortlist_gap || bpred_rdo_satd_prune_k)) {
		fmt_write_str(OS_STDERR, "error: RDO trials require dry-run bpred-rdo without other search options\n");
		return 2;
	}
	if ((tuning.single_pass && tuning.fast_first) ||
	    ((tuning.single_pass || tuning.fast_first) && token_probs_mode == ENC_VP8_TOKEN_PROBS_DEFAULT)) {
		fmt_write_str(OS_STDERR, "error: choose one pass policy with adaptive token probabilities\n");
		return 2;
	}
	if (enable_segmentation && mode != ENC_MODE_BPRED_RDO) {
		fmt_write_str(OS_STDERR, "error: --segmentation requires --mode bpred-rdo\n");
		return 2;
	}
	if (ac_trellis == ENC_TRELLIS_FAST) {
		fmt_write_str(OS_STDERR, "error: --trellis-fast requires a trellis plane option\n");
		return 2;
	}
	if (ac_trellis && (mode != ENC_MODE_BPRED_RDO || bpred_rdo_rate_mode != 2)) {
		fmt_write_str(OS_STDERR, "error: trellis options require bpred-rdo with dry-run rate estimation\n");
		return 2;
	}
	if (reuse_modes && (mode != ENC_MODE_BPRED_RDO || bpred_rdo_rate_mode == 0 ||
	                    token_probs_mode == ENC_VP8_TOKEN_PROBS_DEFAULT)) {
		fmt_write_str(OS_STDERR, "error: --rdo-reuse requires an adaptive bpred-rdo second pass\n");
		return 2;
	}
	if ((lookahead || shortlist_gap || trace_modes) && (mode != ENC_MODE_BPRED_RDO || bpred_rdo_rate_mode != 2)) {
		fmt_write_str(OS_STDERR, "error: experimental RDO search options require dry-run bpred-rdo\n");
		return 2;
	}
	if ((lookahead || trace_modes) && (shortlist_gap || bpred_rdo_satd_prune_k || reuse_modes ||
	                                  ac_trellis || (lookahead && trace_modes))) {
		fmt_write_str(OS_STDERR, "error: lookahead and tracing require exhaustive B_PRED search without trellis\n");
		return 2;
	}
	if ((tuning.fractional || tuning.step_lambda || tuning.spatial || tuning.texture) &&
	    (uint64_t)bpred_rdo_lambda_mul > 16u * (uint64_t)bpred_rdo_lambda_div) {
		fmt_write_str(OS_STDERR, "error: experimental RDO costs require a lambda multiplier ratio <= 16\n");
		return 2;
	}
	if ((trace_modes && enable_profile) || (shortlist_gap && bpred_rdo_satd_prune_k)) {
		fmt_write_str(OS_STDERR, "error: trace/profile and gap/fixed shortlists are mutually exclusive\n");
		return 2;
	}
	const unsigned confident = ENC_FILTER_DETAIL_TIE | ENC_FILTER_STABLE | ENC_FILTER_CONFIDENT;
	if (trial) {
		if (!automatic_search || mode != ENC_MODE_BPRED_RDO || trace_modes) {
			fmt_write_str(OS_STDERR, "error: --photo-trial requires automatic bpred-rdo without tracing\n");
			return 2;
		}
		if (!strcmp(trial, "features")) dump = 1;
		else if (!strcmp(trial, "force")) force = 1;
		else if (!strcmp(trial, "guard")) guard = 1;
		else if (!strcmp(trial, "distilled")) distilled = 1;
		else if (!strcmp(trial, "lambda6")) photo_lambda = 6;
		else if (!strcmp(trial, "lambda8")) photo_lambda = 8;
		else if (!strcmp(trial, "frequency")) tuning.frequency = 1;
		else if (!strcmp(trial, "strong")) tuning.frequency = 4;
		else if (!strcmp(trial, "spectral") || !strcmp(trial, "spectral-local") ||
		         !strcmp(trial, "spectral-chroma") || !strcmp(trial, "perceptual")) {
			perceptual = !strcmp(trial, "perceptual");
			tuning.spectral_quant = 1;
			tuning.local_lambda = perceptual || !strcmp(trial, "spectral-local");
			iterations = perceptual || !strcmp(trial, "spectral-chroma");
		} else if (!strcmp(trial, "exact")) tuning.bound_i16 = 1;
		else if (!strcmp(trial, "gradient")) tuning.filter_policy = ENC_FILTER_GRADIENT;
		else if (!strcmp(trial, "stable")) tuning.filter_policy = ENC_FILTER_STABLE;
		else if (!strcmp(trial, "gradient-stable")) tuning.filter_policy = ENC_FILTER_GRADIENT | ENC_FILTER_STABLE;
		else if (!strcmp(trial, "detail-tie")) tuning.filter_policy = ENC_FILTER_DETAIL_TIE | ENC_FILTER_STABLE;
		else if (!strcmp(trial, "confident")) tuning.filter_policy = confident;
		else if (!strcmp(trial, "adaptive-band")) tuning.spectral_quant = 2;
		else if (!strcmp(trial, "content-band")) tuning.spectral_quant = 4;
		else if (!strcmp(trial, "low-band")) tuning.spectral_quant = 3;
		else if (!strcmp(trial, "chroma-target")) chroma_target = 1;
		else if (!strcmp(trial, "chroma-gate") || !strcmp(trial, "chroma-step")) {
			iterations = 1;
			chroma_gate = !strcmp(trial, "chroma-step") ? 2 : 1;
		} else if (!strcmp(trial, "allocation")) tuning.local_lambda = 2;
		else if (!strcmp(trial, "directional")) directional = DIR_ORIGINAL;
		else if (!strcmp(trial, "directional-balanced")) directional = DIR_BALANCED;
		else if (!strcmp(trial, "directional-edges")) directional = DIR_EDGES;
		else if (!strcmp(trial, "directional-peak")) directional = DIR_PEAK;
		else if (!strcmp(trial, "directional-pair")) directional = DIR_PAIR;
		else if (!strcmp(trial, "directional-silhouette")) directional = DIR_SILHOUETTE;
		else if (!strcmp(trial, "directional-tight")) directional = DIR_TIGHT;
		else if (!strcmp(trial, "directional-retain")) directional = DIR_RETAIN;
		else if (!strcmp(trial, "directional-rgb")) directional = DIR_RGB;
		else if (!strcmp(trial, "directional-boundary")) directional = DIR_BOUNDARY;
		else if (!strcmp(trial, "smooth-map")) smooth = 1;
		else if (!strcmp(trial, "uv-discount")) tuning.uv_discount = 1;
		else if (!strcmp(trial, "tail")) tuning.tail_edit = 1;
		else if (!strcmp(trial, "fitted-pair")) fitted_pair = 1;
		else if (!strcmp(trial, "close-pair")) {
			lookahead = 2;
			tuning.close_lookahead = 1;
		} else if (!strcmp(trial, "magnitude")) tuning.frequency = 2;
		else if (!strcmp(trial, "masked")) tuning.frequency = 3;
		else if (!strcmp(trial, "haar")) tuning.texture = 4;
		else if (!strcmp(trial, "duplicate")) tuning.duplicate = 1;
		else if (!strcmp(trial, "ordered")) tuning.ordered = 1;
		else if (!strcmp(trial, "expand")) tuning.expansion = 1;
		else if (!strcmp(trial, "trellis")) ac_trellis = ENC_TRELLIS_BPRED;
		else if (!strcmp(trial, "joint")) ac_trellis = ENC_TRELLIS_BPRED | ENC_TRELLIS_DC;
		else if (!strcmp(trial, "y2")) ac_trellis = ENC_TRELLIS_Y2;
		else if (!strcmp(trial, "sparse")) ac_trellis = ENC_TRELLIS_BPRED | ENC_TRELLIS_FAST;
		else if (!strcmp(trial, "i16")) ac_trellis = ENC_TRELLIS_I16;
		else if (!strcmp(trial, "uv")) ac_trellis = ENC_TRELLIS_UV;
		else if (!strcmp(trial, "edit")) {
			ac_trellis = ENC_TRELLIS_BPRED;
			tuning.edit = 1;
		} else if (!strcmp(trial, "three")) classes = 3;
		else if (!strcmp(trial, "four")) classes = 4;
		else if (!strcmp(trial, "none")) classes = 0;
		else if (!strcmp(trial, "local")) tuning.local_lambda = 1;
		else if (!strcmp(trial, "local-only")) {
			tuning.local_lambda = 1;
			classes = 0;
		} else if (!strcmp(trial, "sharp")) sharp_chroma = 1;
		else if (!strcmp(trial, "chroma1")) iterations = 1;
		else if (!strcmp(trial, "chroma2")) iterations = 2;
		else if (strcmp(trial, "off")) {
			fmt_write_str(OS_STDERR, "error: unknown --photo-trial\n");
			return 2;
		}
		if (perceptual || tuning.bound_i16) tuning.ordered = tuning.duplicate = tuning.bound_i16 = 1;
		if (dump && enable_profile) {
			fmt_write_str(OS_STDERR, "error: features and profile both require stderr\n");
			return 2;
		}
	}
	if (loopfilter_override >= 0) tuning.filter_policy = 0;
	const int auto_filter = loopfilter_override >= 2 || (loopfilter_override < 0 && mode == ENC_MODE_BPRED_RDO);
	if (auto_filter && mode != ENC_MODE_BPRED_RDO) {
		fmt_write_str(OS_STDERR, "error: automatic deblocking requires --mode bpred-rdo\n");
		return 2;
	}
	const char* in_path = argv[argi++];
	const char* out_path = argv[argi++];

	EncProfile timings = {0};
	EncProfile* profile = enable_profile ? &timings : NULL;
	uint64_t start = enc_profile_start(enable_profile);
	EncPngImage img;
	if (enc_png_read_file_profiled(in_path, &img, profile) != 0) {
		write_path_error(in_path, "enc_png_read_file failed");
		return 1;
	}
	if (!(img.channels == 3 || img.channels == 4)) {
		fmt_write_str(OS_STDERR, in_path);
		fmt_write_str(OS_STDERR, ": unsupported channels=");
		fmt_write_u32(OS_STDERR, img.channels);
		fmt_write_nl(OS_STDERR);
		enc_png_free(&img);
		return 1;
	}
	ENC_PROFILE_ADD(profile, png_ns, start);

	start = enc_profile_start(enable_profile);
	EncYuv420Image yuv;
	const uint32_t stride = img.width * (uint32_t)img.channels;
	if (enc_yuv420_from_rgb_libwebp(img.data, img.width, img.height, stride, img.channels, &yuv) != 0) {
		write_path_error(in_path, "RGB->YUV failed");
		enc_png_free(&img);
		return 1;
	}
	const int soft_filter = loopfilter_override == 3 ||
	    (perceptual && loopfilter_override < 0 && has_photo_color(&yuv));
	const int base_q = enc_vp8_qindex_from_quality_libwebp(quality);
	int min_delta = 0;
	if (chroma_gate) {
		if (!has_photo_color(&yuv)) iterations = 0;
		min_delta = chroma_gate == 1 ? 2 : 1 + vp8_ac_q(base_q) / 8;
		if (min_delta > 6) iterations = 0;
	}
	if ((sharp_chroma && enc_yuv420_sharpen_chroma(&yuv) != 0) ||
	    (iterations && enc_refine_chroma(&yuv, img.data, img.channels, iterations, min_delta) != 0)) {
		write_path_error(in_path, "chroma pre-emphasis failed");
		enc_yuv420_free(&yuv);
		enc_png_free(&img);
		return 1;
	}
	ENC_PROFILE_ADD(profile, yuv_ns, start);

	start = enc_profile_start(enable_profile);
	EncVp8Segmentation segments = {0};
	int strength = 4;
	int dark_edges = 0;
	if (dump) photo_detail(&yuv, PHOTO_DUMP);
	if (fitted_pair) {
		if (photo_detail(&yuv, PHOTO_PAIR)) {
			lookahead = 2;
			tuning.close_lookahead = 1;
		} else tuning.spectral_quant = 2;
	}
	if (distilled) {
		ac_trellis = ENC_TRELLIS_BPRED;
		tuning.edit = photo_detail(&yuv, PHOTO_DISTILLED);
	}
	int photo = automatic_search && mode == ENC_MODE_BPRED_RDO &&
	    (force || (quality > 0 && use_photo_search(&yuv) && !(guard && photo_detail(&yuv, PHOTO_DARK))));
	if (photo && quality > 0 && quality < 25 && loopfilter_override < 0 && !tuning.filter_policy && !perceptual)
		tuning.filter_policy = confident;
	if (directional && !photo && quality >= (directional == DIR_ORIGINAL ? 1 : 2) &&
	    (uint64_t)yuv.width * yuv.height >= 512u * 512u) {
		photo = photo_detail(&yuv, PHOTO_DIRECTIONAL);
		if (photo && directional != DIR_ORIGINAL) {
			dark_edges = directional != DIR_BALANCED;
			tuning.luma_peak = directional == DIR_PEAK;
			if (directional == DIR_SILHOUETTE && loopfilter_override < 0)
				tuning.filter_policy = ENC_FILTER_SILHOUETTE;
			if (directional == DIR_PAIR || directional == DIR_TIGHT || directional == DIR_RETAIN ||
			    directional == DIR_BOUNDARY || directional == DIR_SILHOUETTE) {
				tuning.edge_pair = 1;
				tuning.tight_pair = directional == DIR_TIGHT;
				tuning.retain_ac = directional == DIR_RETAIN;
				tuning.close_lookahead = 1;
				lookahead = 2;
			}
			if (directional == DIR_RGB || directional == DIR_BOUNDARY) {
				EncVp8LoopFilterParams estimate;
				enc_vp8_loopfilter_from_qindex((uint8_t)base_q, &estimate);
				tuning.score_rgb = img.data;
				tuning.rgb_channels = img.channels;
				tuning.score_filter_level = loopfilter_override == 0 ? 0 :
				    soft_filter ? (2 * estimate.level + 1) / 3 : estimate.level;
			}
			photo_lambda = 6;
			strength = dark_edges ? base_q / 12 : 2;
		}
	}
	if (!photo && (tuning.filter_policy & ENC_FILTER_DETAIL_TIE)) tuning.filter_policy = 0;
	if (!photo && tuning.spectral_quant == 4) tuning.spectral_quant = 0;
	if (photo) {
		tuning.single_pass = 1;
		tuning.fractional = 1;
		bpred_rdo_signal_mode = 1;
		bpred_rdo_lambda_mul = photo_lambda;
		bpred_rdo_qscale_uv_ac_pct = 100;
		enable_segmentation = classes;
		// A fixed +/-4 shifts flat regions close to lossless at high quality.
		if (base_q < 20 && base_q / 4 - 1 < strength) strength = base_q < 8 ? 0 : base_q / 4 - 1;
	}
	if (enable_segmentation && (dark_edges
	        ? enc_vp8_segmentation_dark_edges(&yuv, base_q, strength, &segments)
	        : enable_segmentation >= 2
	        ? enc_vp8_segmentation_classes(&yuv, base_q, strength, enable_segmentation, smooth, &segments)
	        : enc_vp8_segmentation_from_luma(&yuv, base_q, &segments)) != 0) {
		write_path_error(in_path, "segmentation failed");
		enc_yuv420_free(&yuv);
		enc_png_free(&img);
		return 1;
	}
	ENC_PROFILE_ADD(profile, segmentation_ns, start);
	const EncVp8Segmentation* segmentation = segments.ids ? &segments : NULL;

	uint8_t* y_modes = NULL;
	size_t y_modes_count = 0;
	uint8_t* b_modes = NULL;
	size_t b_modes_count = 0;
	uint8_t* uv_modes = NULL;
	size_t uv_modes_count = 0;
	int16_t* coeffs = NULL;
	size_t coeffs_count = 0;
	uint8_t qindex = 0;
	EncVp8LoopFilterParams filter = {0};

	int rc = 0;
	start = enc_profile_start(enable_profile);
	if (mode == ENC_MODE_DC) {
		rc = enc_vp8_encode_dc_pred_inloop(&yuv, quality, &coeffs, &coeffs_count, &qindex);
	} else if (mode == ENC_MODE_I16) {
		rc = enc_vp8_encode_i16x16_uv_sad_inloop(&yuv,
		                                         quality,
		                                         &y_modes,
		                                         &y_modes_count,
		                                         &uv_modes,
		                                         &uv_modes_count,
		                                         &coeffs,
		                                         &coeffs_count,
		                                         &qindex);
	} else if (mode == ENC_MODE_BPRED_RDO) {
		tuning.lambda_mul = (uint32_t)bpred_rdo_lambda_mul;
		tuning.lambda_div = (uint32_t)bpred_rdo_lambda_div;
		tuning.rate_mode = (uint32_t)bpred_rdo_rate_mode;
		tuning.signal_mode = (uint32_t)bpred_rdo_signal_mode;
		tuning.quant_mode = (uint32_t)bpred_rdo_quant_mode;
		tuning.ac_deadzone_pct = (uint32_t)bpred_rdo_ac_deadzone_pct;
		tuning.qscale_y_dc_pct = (uint32_t)bpred_rdo_qscale_y_dc_pct;
		tuning.qscale_y_ac_pct = (uint32_t)bpred_rdo_qscale_y_ac_pct;
		tuning.qscale_uv_dc_pct = (uint32_t)bpred_rdo_qscale_uv_dc_pct;
		tuning.qscale_uv_ac_pct = (uint32_t)bpred_rdo_qscale_uv_ac_pct;
		tuning.satd_prune_k = (uint32_t)bpred_rdo_satd_prune_k;
		tuning.ac_trellis = (uint32_t)ac_trellis;
		tuning.reuse_modes = (uint32_t)reuse_modes;
		tuning.lookahead_width = (uint32_t)lookahead;
		tuning.shortlist_gap_pct = (uint32_t)shortlist_gap;
		tuning.trace_modes = (uint32_t)trace_modes;
		tuning.trace_partitions = (unsigned)token_partitions;
		tuning.trace_skip = enable_mb_skip;
		tuning.profile = profile;
		if (trace_modes) {
			static const char header[] = "pass,mb,block,qindex,satd0,satd1,satd2,satd3,satd4,satd5,satd6,satd7,satd8,satd9,"
			    "cost0,cost1,cost2,cost3,cost4,cost5,cost6,cost7,cost8,cost9,"
			    "sse0,sse1,sse2,sse3,sse4,sse5,sse6,sse7,sse8,sse9,"
			    "est0,est1,est2,est3,est4,est5,est6,est7,est8,est9,"
			    "replay0,replay1,replay2,replay3,replay4,replay5,replay6,replay7,replay8,replay9,"
			    "signal0,signal1,signal2,signal3,signal4,signal5,signal6,signal7,signal8,signal9,"
			    "left,above,lambda,winner,adaptive_trials\n";
			if (os_write_all(OS_STDERR, header, sizeof(header) - 1) != 0) {
				enc_yuv420_free(&yuv);
				enc_png_free(&img);
				free(segments.ids);
				return 1;
			}
		}
		EncYuv420Image target = yuv;
		uint8_t* target_planes = NULL;
		if (chroma_target && has_photo_color(&yuv)) {
			const size_t plane = (size_t)yuv.uv_stride * ((yuv.height + 1) / 2);
			target_planes = malloc(2 * plane);
			if (target_planes) {
				target.u = target_planes;
				target.v = target_planes + plane;
				memcpy(target.u, yuv.u, plane);
				memcpy(target.v, yuv.v, plane);
			}
			if (!target_planes || enc_refine_chroma(&target, img.data, img.channels, 1, 2) != 0) {
				write_path_error(in_path, "chroma target failed");
				free(target_planes);
				free(segments.ids);
				enc_yuv420_free(&yuv);
				enc_png_free(&img);
				return 1;
			}
			tuning.chroma_target = &target;
		}
		rc = enc_vp8_encode_bpred_uv_rdo_inloop(&yuv,
		                                       quality,
						       token_probs_mode,
		                                       &y_modes,
		                                       &y_modes_count,
		                                       &b_modes,
		                                       &b_modes_count,
		                                       &uv_modes,
		                                       &uv_modes_count,
		                                       &coeffs,
		                                       &coeffs_count,
									   &qindex,
									   segmentation,
									   auto_filter ? &filter : NULL,
									   &tuning);
		free(target_planes);
	} else {
		rc = enc_vp8_encode_bpred_uv_sad_inloop(&yuv,
		                                       quality,
		                                       &y_modes,
		                                       &y_modes_count,
		                                       &b_modes,
		                                       &b_modes_count,
		                                       &uv_modes,
		                                       &uv_modes_count,
		                                       &coeffs,
		                                       &coeffs_count,
		                                       &qindex);
	}
	ENC_PROFILE_ADD(profile, analysis_ns, start);
	if (rc != 0) {
		write_path_error(in_path, "VP8 analysis/quant/recon failed");
		free(segments.ids);
		free(coeffs);
		free(uv_modes);
		free(b_modes);
		free(y_modes);
		enc_yuv420_free(&yuv);
		enc_png_free(&img);
		return 1;
	}

	start = enc_profile_start(enable_profile);
	uint8_t* vp8 = NULL;
	size_t vp8_size = 0;
	const int enable_loopfilter = auto_filter || loopfilter_override == 1;
	const EncVp8LoopFilterParams* lf = NULL;
	if (enable_loopfilter) {
		if (!auto_filter) enc_vp8_loopfilter_from_qindex(qindex, &filter);
		if (soft_filter) {
			EncVp8LoopFilterParams fixed;
			enc_vp8_loopfilter_from_qindex(qindex, &fixed);
			const unsigned cap = (2 * fixed.level + 1) / 3;
			if (filter.level > cap) filter.level = (uint8_t)cap;
		}
		lf = &filter;
	}
	const int bpred = mode == ENC_MODE_BPRED || mode == ENC_MODE_BPRED_RDO;
	timings.verify_replay = trace_modes;
	rc = enc_vp8_build_keyframe_intra_coeffs_ex_probs(img.width, img.height, qindex,
	                                                 0, 0, 0, 0, 0, bpred && enable_mb_skip,
	                                                 y_modes, uv_modes, b_modes, lf,
	                                                 bpred ? token_probs_mode : ENC_VP8_TOKEN_PROBS_DEFAULT,
	                                                 segmentation, (unsigned)token_partitions, token_schedule,
	                                                 coeffs, coeffs_count, trace_modes ? &timings : profile, &vp8, &vp8_size);
	free(segments.ids);
	ENC_PROFILE_ADD(profile, assembly_ns, start);

	if (rc != 0 || !vp8 || vp8_size == 0) {
		write_path_error(in_path, "VP8 bitstream build failed");
		free(vp8);
		free(coeffs);
		free(uv_modes);
		free(b_modes);
		free(y_modes);
		enc_yuv420_free(&yuv);
		enc_png_free(&img);
		return 1;
	}

	start = enc_profile_start(enable_profile);
	if (enc_webp_write_vp8_file(out_path, vp8, vp8_size) != 0) {
		write_path_error(out_path, "enc_webp_write_vp8_file failed");
		free(vp8);
		free(coeffs);
		free(uv_modes);
		free(b_modes);
		free(y_modes);
		enc_yuv420_free(&yuv);
		enc_png_free(&img);
		return 1;
	}
	ENC_PROFILE_ADD(profile, output_ns, start);
	if (profile) {
		print_profile(profile);
		fmt_write_str(OS_STDERR, "filter_level,count,");
		fmt_write_u32(OS_STDERR, filter.level);
		fmt_write_nl(OS_STDERR);
		fmt_write_str(OS_STDERR, photo ? "photo_policy,count,1\n" : "photo_policy,count,0\n");
	}

	free(vp8);
	free(coeffs);
	free(uv_modes);
	free(b_modes);
	free(y_modes);
	enc_yuv420_free(&yuv);
	enc_png_free(&img);
	return 0;
}
