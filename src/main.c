#include "common/fmt.h"
#include "common/os.h"
#include "decoder/webp_container.h"
#include "decoder/vp8_header.h"
#include "decoder/vp8_frame_header_basic.h"
#include "decoder/vp8_tokens.h"
#include "decoder/vp8_recon.h"
#include "decoder/vp8_loopfilter.h"

#include "decoder/yuv2rgb_ppm.h"
#include "decoder/yuv2rgb_png.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void usage(void) {
	fmt_write_str(OS_STDERR, "Usage:\n");
	fmt_write_str(OS_STDERR, "  decoder -info <file.webp>\n");
	fmt_write_str(OS_STDERR, "  decoder -yuv <file.webp> <out.i420>\n");
	fmt_write_str(OS_STDERR, "  decoder -yuvf <file.webp> <out.i420>\n");

	fmt_write_str(OS_STDERR, "  decoder -probe <file.webp>\n");
	fmt_write_str(OS_STDERR, "  decoder -dump_mb <file.webp> [mb_index|csv|probs]\n");
	fmt_write_str(OS_STDERR, "  decoder -ppm <file.webp> <out.ppm>\n");
	fmt_write_str(OS_STDERR, "  decoder -ppm-stream <file.webp> > <out.ppm>\n");
#ifdef WEBP_HAVE_WORKER
	fmt_write_str(OS_STDERR, "  decoder -ppm-worker <file.webp> > <out.ppm>\n");
#endif
	fmt_write_str(OS_STDERR, "  decoder -png <file.webp> <out.png>\n");
	fmt_write_str(OS_STDERR, "  decoder -profile_stages <file.webp> <out.ppm>\n");
	fmt_write_str(OS_STDERR, "  decoder -profile_micro <file.webp> <out.ppm>\n");
	fmt_write_str(OS_STDERR, "  decoder -diff_mb <file.webp> <oracle.i420>\n");
}

static void print_mb_mode_u8(uint8_t v, const char* const* names, uint32_t n) {
	if ((uint32_t)v < n && names[v]) {
		fmt_write_str(OS_STDOUT, names[v]);
	} else {
		fmt_write_u32(OS_STDOUT, (uint32_t)v);
	}
}

static void print_coeff_stats(const Vp8CoeffStats* cs) {
	fmt_write_str(OS_STDOUT, "  Coeff hash:       ");
	fmt_write_u64(OS_STDOUT, cs->coeff_hash_fnv1a64);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Part0 bytes used: ");
	fmt_write_u32(OS_STDOUT, cs->part0_bytes_used);
	fmt_write_str(OS_STDOUT, " /");
	fmt_write_u32(OS_STDOUT, cs->part0_size_bytes);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Token bytes used: ");
	fmt_write_u32(OS_STDOUT, cs->token_part_bytes_used);
	fmt_write_str(OS_STDOUT, " /");
	fmt_write_u32(OS_STDOUT, cs->token_part_size_bytes);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Part0 overread:   ");
	fmt_write_str(OS_STDOUT, cs->part0_overread ? "Yes\n" : "No\n");
	fmt_write_str(OS_STDOUT, "  Part0 overread b: ");
	fmt_write_u32(OS_STDOUT, cs->part0_overread_bytes);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Token overread:   ");
	fmt_write_str(OS_STDOUT, cs->token_overread ? "Yes\n" : "No\n");
	fmt_write_str(OS_STDOUT, "  Token overread b: ");
	fmt_write_u32(OS_STDOUT, cs->token_overread_bytes);
	fmt_write_nl(OS_STDOUT);
	if (cs->token_overread && cs->token_overread_mb_index != 0xFFFFFFFFu) {
		fmt_write_str(OS_STDOUT, "  Token overread @: MB ");
		fmt_write_u32(OS_STDOUT, cs->token_overread_mb_index);
		fmt_write_str(OS_STDOUT, " plane=");
		switch (cs->token_overread_plane) {
			case 0: fmt_write_str(OS_STDOUT, "Y"); break;
			case 1: fmt_write_str(OS_STDOUT, "Y2"); break;
			case 2: fmt_write_str(OS_STDOUT, "U"); break;
			case 3: fmt_write_str(OS_STDOUT, "V"); break;
			default: fmt_write_str(OS_STDOUT, "?"); break;
		}
		fmt_write_str(OS_STDOUT, " blk=");
		fmt_write_u32(OS_STDOUT, cs->token_overread_block_index);
		fmt_write_str(OS_STDOUT, " i=");
		fmt_write_u32(OS_STDOUT, cs->token_overread_coeff_i);
		fmt_write_str(OS_STDOUT, " stage=");
		fmt_write_u32(OS_STDOUT, cs->token_overread_stage);
		fmt_write_nl(OS_STDOUT);
	}
}

static void print_token_entropy_profile(const Vp8CoeffStats* cs) {
	fmt_write_str(OS_STDOUT, "  Coeff bool calls: ");
	fmt_write_u64(OS_STDOUT, cs->coeff_bool_calls);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff token bools:");
	fmt_write_u64(OS_STDOUT, cs->coeff_token_bool_calls);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff token reads:");
	fmt_write_u64(OS_STDOUT, cs->coeff_token_reads);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff path bits:  ");
	fmt_write_u64(OS_STDOUT, cs->coeff_token_path_bits);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff zero tokens:");
	fmt_write_u32(OS_STDOUT, cs->coeff_zero_tokens);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff one tokens: ");
	fmt_write_u32(OS_STDOUT, cs->coeff_one_tokens);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff sign bits:  ");
	fmt_write_u32(OS_STDOUT, cs->coeff_sign_bits);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff ctx updates:");
	fmt_write_u32(OS_STDOUT, cs->coeff_context_updates);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Coeff extra bits: ");
	fmt_write_u64(OS_STDOUT, cs->coeff_extra_bits);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  Extra CAT1..6:    ");
	for (int i = 0; i < 6; i++) {
		if (i) fmt_write_str(OS_STDOUT, "/");
		fmt_write_u32(OS_STDOUT, cs->coeff_extra_category_counts[i]);
	}
	fmt_write_nl(OS_STDOUT);
}

static int cmd_probe(const char* path) {
	ByteSpan file;
	if (os_map_file_readonly(path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Vp8CoeffStats base;
	if (vp8_decode_coeff_stats(vp8_payload, &base) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 macroblock/token decode failed\n");
		os_unmap_file(file);
		return 1;
	}

	const size_t pad = 2048;
	uint8_t* buf = (uint8_t*)malloc(vp8_payload.size + pad);
	if (!buf) {
		fmt_write_str(OS_STDERR, "error: out of memory\n");
		os_unmap_file(file);
		return 1;
	}
	memcpy(buf, vp8_payload.data, vp8_payload.size);

	Vp8CoeffStats zpad;
	memset(buf + vp8_payload.size, 0x00, pad);
	ByteSpan vp8_zpad = {.data = buf, .size = vp8_payload.size + pad};
	if (vp8_decode_coeff_stats(vp8_zpad, &zpad) != 0) {
		fmt_write_str(OS_STDERR, "error: padded(0x00) decode failed\n");
		free(buf);
		os_unmap_file(file);
		return 1;
	}

	Vp8CoeffStats fpad;
	memset(buf + vp8_payload.size, 0xFF, pad);
	ByteSpan vp8_fpad = {.data = buf, .size = vp8_payload.size + pad};
	if (vp8_decode_coeff_stats(vp8_fpad, &fpad) != 0) {
		fmt_write_str(OS_STDERR, "error: padded(0xFF) decode failed\n");
		free(buf);
		os_unmap_file(file);
		return 1;
	}

	fmt_write_str(OS_STDOUT, "File: ");
	fmt_write_str(OS_STDOUT, path);
	fmt_write_nl(OS_STDOUT);

	fmt_write_str(OS_STDOUT, "Baseline:\n");
	print_coeff_stats(&base);

	fmt_write_str(OS_STDOUT, "Padded (0x00, +2048 bytes):\n");
	print_coeff_stats(&zpad);

	fmt_write_str(OS_STDOUT, "Padded (0xFF, +2048 bytes):\n");
	print_coeff_stats(&fpad);

	fmt_write_str(OS_STDOUT, "Probe result (hash equality):\n");
	fmt_write_str(OS_STDOUT, "  baseline vs 0x00: ");
	fmt_write_str(OS_STDOUT, (base.coeff_hash_fnv1a64 == zpad.coeff_hash_fnv1a64) ? "SAME\n" : "DIFF\n");
	fmt_write_str(OS_STDOUT, "  0x00 vs 0xFF:     ");
	fmt_write_str(OS_STDOUT, (zpad.coeff_hash_fnv1a64 == fpad.coeff_hash_fnv1a64) ? "SAME\n" : "DIFF\n");

	free(buf);
	os_unmap_file(file);
	return 0;
}

static int dump_mb_csv(const Vp8DecodedFrame* f) {
	fmt_write_str(OS_STDOUT, "mb,segment,qindex,filter_base,skip,y,uv,b0,b1,b2,b3,b4,b5,b6,b7,b8,b9,b10,b11,b12,b13,b14,b15,"
	              "nz0,nz1,nz2,nz3,nz4,nz5,nz6,nz7,nz8,nz9,nz10,nz11,nz12,nz13,nz14,nz15,y2_nz,u_nz,v_nz\n");
	for (uint32_t i = 0; i < f->mb_total; i++) {
		const unsigned seg = f->segment_id[i];
		int q = f->q_index;
		if (f->segmentation_enabled) q = (f->segmentation_abs ? 0 : q) + f->seg_quant_idx[seg];
		uint32_t fields[42] = {i, seg, (uint32_t)(q < 0 ? 0 : q > 127 ? 127 : q),
		                       f->lf_level, f->skip_coeff[i], f->ymode[i], f->uv_mode[i]};
		for (unsigned k = 0; k < 16; k++) {
			fields[7 + k] = f->ymode[i] == 4 ? f->bmode[i * 16 + k] : 10;
			for (unsigned b = 0; b < 16; b++)
				fields[23 + k] += f->coeff_y[(size_t)i * 256 + 16 * b + k] != 0;
			fields[39] += f->ymode[i] != 4 && f->coeff_y2[i * 16 + k] != 0;
			for (unsigned b = 0; b < 4; b++) {
				fields[40] += f->coeff_u[i * 64 + 16 * b + k] != 0;
				fields[41] += f->coeff_v[i * 64 + 16 * b + k] != 0;
			}
		}
		char row[42 * 11], *p = row;
		for (unsigned j = 0; j < 42; j++) {
			char digits[10];
			unsigned n = 0;
			do {
				digits[n++] = (char)('0' + fields[j] % 10);
				fields[j] /= 10;
			} while (fields[j]);
			while (n) *p++ = digits[--n];
			*p++ = j == 41 ? '\n' : ',';
		}
		if (os_write_all(OS_STDOUT, row, (size_t)(p - row)) != 0) {
			fmt_write_str(OS_STDERR, "error: cannot write macroblock CSV\n");
			return 1;
		}
	}
	return 0;
}

static int cmd_dump_mb(const char* path, uint32_t mb_index, int csv) {
	ByteSpan file;
	if (os_map_file_readonly(path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Vp8DecodedFrame f;
	if (vp8_decode_decoded_frame(vp8_payload, &f) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 macroblock/token decode failed\n");
		os_unmap_file(file);
		return 1;
	}

	if (csv == 2) {
		uint8_t probs[4][8][3][11];
		vp8_copy_coeff_probs(probs);
		rc = os_write_all(OS_STDOUT, probs, sizeof(probs));
		if (rc) fmt_write_str(OS_STDERR, "error: cannot write coefficient probabilities\n");
		vp8_decoded_frame_free(&f);
		os_unmap_file(file);
		return rc != 0;
	}
	if (csv) {
		rc = dump_mb_csv(&f);
		vp8_decoded_frame_free(&f);
		os_unmap_file(file);
		return rc;
	}
	if (mb_index >= f.mb_total) {
		fmt_write_str(OS_STDERR, "error: mb_index out of range\n");
		vp8_decoded_frame_free(&f);
		os_unmap_file(file);
		return 1;
	}

	static const char* const ymode_names[5] = {"DC", "V", "H", "TM", "B_PRED"};
	static const char* const uv_names[4] = {"DC", "V", "H", "TM"};
	static const char* const bmode_names[10] = {"B_DC", "B_TM", "B_VE", "B_HE", "B_LD", "B_RD", "B_VR", "B_VL", "B_HD",
	                                         "B_HU"};

	fmt_write_str(OS_STDOUT, "File: ");
	fmt_write_str(OS_STDOUT, path);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "MB index: ");
	fmt_write_u32(OS_STDOUT, mb_index);
	fmt_write_str(OS_STDOUT, " (cols=");
	fmt_write_u32(OS_STDOUT, f.mb_cols);
	fmt_write_str(OS_STDOUT, ", rows=");
	fmt_write_u32(OS_STDOUT, f.mb_rows);
	fmt_write_str(OS_STDOUT, ")\n");

	fmt_write_str(OS_STDOUT, "  q_index:    ");
	fmt_write_u32(OS_STDOUT, f.q_index);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  dq (y1dc,y2dc,y2ac,uvdc,uvac): ");
	fmt_write_i32(OS_STDOUT, f.y1_dc_delta_q);
	fmt_write_str(OS_STDOUT, " ");
	fmt_write_i32(OS_STDOUT, f.y2_dc_delta_q);
	fmt_write_str(OS_STDOUT, " ");
	fmt_write_i32(OS_STDOUT, f.y2_ac_delta_q);
	fmt_write_str(OS_STDOUT, " ");
	fmt_write_i32(OS_STDOUT, f.uv_dc_delta_q);
	fmt_write_str(OS_STDOUT, " ");
	fmt_write_i32(OS_STDOUT, f.uv_ac_delta_q);
	fmt_write_nl(OS_STDOUT);

	fmt_write_str(OS_STDOUT, "  segmentation_enabled: ");
	fmt_write_u32(OS_STDOUT, f.segmentation_enabled);
	fmt_write_nl(OS_STDOUT);
	if (f.segmentation_enabled) {
		fmt_write_str(OS_STDOUT, "  segmentation_abs:     ");
		fmt_write_u32(OS_STDOUT, f.segmentation_abs);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  seg_quant_idx:        ");
		for (int i = 0; i < 4; i++) {
			fmt_write_i32(OS_STDOUT, f.seg_quant_idx[i]);
			fmt_write_str(OS_STDOUT, (i == 3) ? "\n" : " ");
		}
	}

	fmt_write_str(OS_STDOUT, "  segment_id: ");
	fmt_write_u32(OS_STDOUT, f.segment_id[mb_index]);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  skip_coeff: ");
	fmt_write_u32(OS_STDOUT, f.skip_coeff[mb_index]);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  ymode:      ");
	print_mb_mode_u8(f.ymode[mb_index], ymode_names, 5);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "  uv_mode:    ");
	print_mb_mode_u8(f.uv_mode[mb_index], uv_names, 4);
	fmt_write_nl(OS_STDOUT);

	if (f.ymode[mb_index] == 4) {
		fmt_write_str(OS_STDOUT, "  bmode 4x4:\n");
		for (uint32_t rr = 0; rr < 4; rr++) {
			fmt_write_str(OS_STDOUT, "    ");
			for (uint32_t cc = 0; cc < 4; cc++) {
				uint8_t m = f.bmode[(size_t)mb_index * 16u + (size_t)(rr * 4u + cc)];
				print_mb_mode_u8(m, bmode_names, 10);
				fmt_write_str(OS_STDOUT, (cc == 3) ? "\n" : " ");
			}
		}
	}

	// Print coefficient samples (enough to spot obvious corruption).
	const int16_t* y2 = f.coeff_y2 + (size_t)mb_index * 16u;
	fmt_write_str(OS_STDOUT, "  Y2 coeff[0..15]: ");
	for (int i = 0; i < 16; i++) {
		fmt_write_i32(OS_STDOUT, y2[i]);
		fmt_write_str(OS_STDOUT, (i == 15) ? "\n" : " ");
	}
	const int16_t* y0 = f.coeff_y + ((size_t)mb_index * 16u + 0u) * 16u;
	fmt_write_str(OS_STDOUT, "  Y block0 coeff[0..15]: ");
	for (int i = 0; i < 16; i++) {
		fmt_write_i32(OS_STDOUT, y0[i]);
		fmt_write_str(OS_STDOUT, (i == 15) ? "\n" : " ");
	}
	const int16_t* u0 = f.coeff_u + ((size_t)mb_index * 4u + 0u) * 16u;
	fmt_write_str(OS_STDOUT, "  U block0 coeff[0..15]: ");
	for (int i = 0; i < 16; i++) {
		fmt_write_i32(OS_STDOUT, u0[i]);
		fmt_write_str(OS_STDOUT, (i == 15) ? "\n" : " ");
	}
	const int16_t* v0 = f.coeff_v + ((size_t)mb_index * 4u + 0u) * 16u;
	fmt_write_str(OS_STDOUT, "  V block0 coeff[0..15]: ");
	for (int i = 0; i < 16; i++) {
		fmt_write_i32(OS_STDOUT, v0[i]);
		fmt_write_str(OS_STDOUT, (i == 15) ? "\n" : " ");
	}

	// Quick view of chroma DCs across all 4 sub-blocks.
	fmt_write_str(OS_STDOUT, "  U DCs: ");
	for (int b = 0; b < 4; b++) {
		const int16_t* ub = f.coeff_u + ((size_t)mb_index * 4u + (size_t)b) * 16u;
		fmt_write_i32(OS_STDOUT, ub[0]);
		fmt_write_str(OS_STDOUT, (b == 3) ? "\n" : " ");
	}
	fmt_write_str(OS_STDOUT, "  V DCs: ");
	for (int b = 0; b < 4; b++) {
		const int16_t* vb = f.coeff_v + ((size_t)mb_index * 4u + (size_t)b) * 16u;
		fmt_write_i32(OS_STDOUT, vb[0]);
		fmt_write_str(OS_STDOUT, (b == 3) ? "\n" : " ");
	}

	// Also show global stats summary relevant to the overread concerns.
	fmt_write_str(OS_STDOUT, "  Token overread: ");
	fmt_write_str(OS_STDOUT, f.stats.token_overread ? "Yes\n" : "No\n");
	fmt_write_str(OS_STDOUT, "  Token overread b: ");
	fmt_write_u32(OS_STDOUT, f.stats.token_overread_bytes);
	fmt_write_nl(OS_STDOUT);

	vp8_decoded_frame_free(&f);
	os_unmap_file(file);
	return 0;
}

static int cmd_info(const char* path) {
	ByteSpan file;
	if (os_map_file_readonly(path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	fmt_write_str(OS_STDOUT, "File: ");
	fmt_write_str(OS_STDOUT, path);
	fmt_write_nl(OS_STDOUT);

	fmt_write_str(OS_STDOUT, "RIFF size: ");
	fmt_write_u32(OS_STDOUT, c.riff_size);
	fmt_write_str(OS_STDOUT, " (expected total ");
	fmt_write_size(OS_STDOUT, (size_t)c.riff_size + 8);
	fmt_write_str(OS_STDOUT, ", actual ");
	fmt_write_size(OS_STDOUT, c.actual_size);
	fmt_write_str(OS_STDOUT, ")\n");

	size_t vp8_chunk_header_off = (c.vp8_chunk_offset >= 8) ? (c.vp8_chunk_offset - 8) : 0;
	uint32_t vp8_total_len = c.vp8_chunk_size + 8;

	fmt_write_str(OS_STDOUT, "Chunk VP8  at offset ");
	fmt_write_size(OS_STDOUT, vp8_chunk_header_off);
	fmt_write_str(OS_STDOUT, ", length ");
	fmt_write_u32(OS_STDOUT, vp8_total_len);
	fmt_write_nl(OS_STDOUT);

	fmt_write_str(OS_STDOUT, "  (payload offset ");
	fmt_write_size(OS_STDOUT, c.vp8_chunk_offset);
	fmt_write_str(OS_STDOUT, ", payload length ");
	fmt_write_u32(OS_STDOUT, c.vp8_chunk_size);
	fmt_write_str(OS_STDOUT, ")\n");

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};
	Vp8KeyFrameHeader h;
	if (vp8_parse_keyframe_header(vp8_payload, &h) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 key-frame header parse failed\n");
		os_unmap_file(file);
		return 1;
	}
	{
		fmt_write_str(OS_STDOUT, "  Parsing lossy bitstream...\n");
		fmt_write_str(OS_STDOUT, "  Key frame:        ");
		fmt_write_str(OS_STDOUT, h.is_key_frame ? "Yes\n" : "No\n");
		fmt_write_str(OS_STDOUT, "  Profile:          ");
		fmt_write_u32(OS_STDOUT, h.profile);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  Display:          ");
		fmt_write_str(OS_STDOUT, h.show_frame ? "Yes\n" : "No\n");
		fmt_write_str(OS_STDOUT, "  Part. 0 length:   ");
		fmt_write_u32(OS_STDOUT, (uint32_t)h.first_partition_len);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  Width:            ");
		fmt_write_u32(OS_STDOUT, h.width);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  X scale:          ");
		fmt_write_u32(OS_STDOUT, h.x_scale);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  Height:           ");
		fmt_write_u32(OS_STDOUT, h.height);
		fmt_write_nl(OS_STDOUT);
		fmt_write_str(OS_STDOUT, "  Y scale:          ");
		fmt_write_u32(OS_STDOUT, h.y_scale);
		fmt_write_nl(OS_STDOUT);

		Vp8FrameHeaderBasic fh;
		if (vp8_parse_frame_header_basic(vp8_payload, &fh) != 0) {
			fmt_write_str(OS_STDERR, "error: VP8 frame header parse failed\n");
			os_unmap_file(file);
			return 1;
		}
		{
			fmt_write_str(OS_STDOUT, "  Color space:      ");
			fmt_write_u32(OS_STDOUT, fh.color_space);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Clamp type:       ");
			fmt_write_u32(OS_STDOUT, fh.clamp_type);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Use segment:      ");
			fmt_write_u32(OS_STDOUT, fh.use_segment);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Simple filter:    ");
			fmt_write_u32(OS_STDOUT, fh.simple_filter);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Level:            ");
			fmt_write_u32(OS_STDOUT, fh.filter_level);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Sharpness:        ");
			fmt_write_u32(OS_STDOUT, fh.sharpness);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Use lf delta:     ");
			fmt_write_u32(OS_STDOUT, fh.use_lf_delta);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Total partitions: ");
			fmt_write_u32(OS_STDOUT, fh.total_partitions);
			fmt_write_nl(OS_STDOUT);
			// If multiple token partitions exist, print their lengths.
			if (fh.total_partitions > 1) {
				for (uint32_t i = 1; i < fh.total_partitions; i++) {
					fmt_write_str(OS_STDOUT, "  Part. ");
					fmt_write_u32(OS_STDOUT, i);
					fmt_write_str(OS_STDOUT, " length:   ");
					fmt_write_u32(OS_STDOUT, fh.part_sizes[i]);
					fmt_write_nl(OS_STDOUT);
				}
			}
			fmt_write_str(OS_STDOUT, "  Base Q:           ");
			fmt_write_u32(OS_STDOUT, fh.base_q);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  DQ Y1 DC:         ");
			fmt_write_i32(OS_STDOUT, fh.dq_y1_dc);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  DQ Y2 DC:         ");
			fmt_write_i32(OS_STDOUT, fh.dq_y2_dc);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  DQ Y2 AC:         ");
			fmt_write_i32(OS_STDOUT, fh.dq_y2_ac);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  DQ UV DC:         ");
			fmt_write_i32(OS_STDOUT, fh.dq_uv_dc);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  DQ UV AC:         ");
			fmt_write_i32(OS_STDOUT, fh.dq_uv_ac);
			fmt_write_nl(OS_STDOUT);
		}


		Vp8CoeffStats cs;
		if (vp8_decode_coeff_stats(vp8_payload, &cs) != 0) {
			fmt_write_str(OS_STDERR, "error: VP8 macroblock/token decode failed\n");
			os_unmap_file(file);
			return 1;
		}
		{
			fmt_write_str(OS_STDOUT, "  MB cols:          ");
			fmt_write_u32(OS_STDOUT, cs.mb_cols);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  MB rows:          ");
			fmt_write_u32(OS_STDOUT, cs.mb_rows);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  MB total:         ");
			fmt_write_u32(OS_STDOUT, cs.mb_total);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  MB skip_coeff:    ");
			fmt_write_u32(OS_STDOUT, cs.mb_skip_coeff);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  MB B_PRED:        ");
			fmt_write_u32(OS_STDOUT, cs.mb_b_pred);
			fmt_write_nl(OS_STDOUT);
			print_coeff_stats(&cs);
			fmt_write_str(OS_STDOUT, "  Ymode DC:         ");
			fmt_write_u32(OS_STDOUT, cs.ymode_counts[0]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Ymode V:          ");
			fmt_write_u32(OS_STDOUT, cs.ymode_counts[1]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Ymode H:          ");
			fmt_write_u32(OS_STDOUT, cs.ymode_counts[2]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Ymode TM:         ");
			fmt_write_u32(OS_STDOUT, cs.ymode_counts[3]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Ymode B_PRED:     ");
			fmt_write_u32(OS_STDOUT, cs.ymode_counts[4]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  UVmode DC:        ");
			fmt_write_u32(OS_STDOUT, cs.uv_mode_counts[0]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  UVmode V:         ");
			fmt_write_u32(OS_STDOUT, cs.uv_mode_counts[1]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  UVmode H:         ");
			fmt_write_u32(OS_STDOUT, cs.uv_mode_counts[2]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  UVmode TM:        ");
			fmt_write_u32(OS_STDOUT, cs.uv_mode_counts[3]);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Coeff nonzero:    ");
			fmt_write_u32(OS_STDOUT, cs.coeff_nonzero_total);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Coeff EOB tokens: ");
			fmt_write_u32(OS_STDOUT, cs.coeff_eob_tokens);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Coeff abs max:    ");
			fmt_write_u32(OS_STDOUT, cs.coeff_abs_max);
			fmt_write_nl(OS_STDOUT);
			print_token_entropy_profile(&cs);
			fmt_write_str(OS_STDOUT, "  Blocks nonzero Y2:");
			fmt_write_u32(OS_STDOUT, cs.blocks_nonzero_y2);
			fmt_write_str(OS_STDOUT, " /");
			fmt_write_u32(OS_STDOUT, cs.blocks_total_y2);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Blocks nonzero Y: ");
			fmt_write_u32(OS_STDOUT, cs.blocks_nonzero_y);
			fmt_write_str(OS_STDOUT, " /");
			fmt_write_u32(OS_STDOUT, cs.blocks_total_y);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Blocks nonzero U: ");
			fmt_write_u32(OS_STDOUT, cs.blocks_nonzero_u);
			fmt_write_str(OS_STDOUT, " /");
			fmt_write_u32(OS_STDOUT, cs.blocks_total_u);
			fmt_write_nl(OS_STDOUT);
			fmt_write_str(OS_STDOUT, "  Blocks nonzero V: ");
			fmt_write_u32(OS_STDOUT, cs.blocks_nonzero_v);
			fmt_write_str(OS_STDOUT, " /");
			fmt_write_u32(OS_STDOUT, cs.blocks_total_v);
			fmt_write_nl(OS_STDOUT);
		}
	}

	os_unmap_file(file);
	return 0;
}

static int write_i420(OsFile fd, const Yuv420Image* img) {
	const uint32_t uv_w = (img->width + 1u) / 2u;
	const uint32_t uv_h = (img->height + 1u) / 2u;
	if (os_write_rows(fd, img->y, img->width, img->height, img->stride_y) != 0 ||
	    os_write_rows(fd, img->u, uv_w, uv_h, img->stride_uv) != 0 ||
	    os_write_rows(fd, img->v, uv_w, uv_h, img->stride_uv) != 0) return -1;
	return 0;
}

static int cmd_yuv(const char* in_path, const char* out_path) {
	ByteSpan file;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Yuv420Image img;
	if (vp8_decode_reconstruct_keyframe_yuv(vp8_payload, &img) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 decode/reconstruction failed\n");
		os_unmap_file(file);
		return 1;
	}

	OsFile fd = os_open_output(out_path);
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	int wrc = write_i420(fd, &img);
	const int close_rc = os_close(fd);

	if (wrc != 0 || close_rc != 0) {
		fmt_write_str(OS_STDERR, "error: write failed\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	yuv420_free(&img);
	os_unmap_file(file);
	return 0;
}

static int cmd_yuvf(const char* in_path, const char* out_path) {
	ByteSpan file;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Yuv420Image img;
	if (vp8_decode_reconstruct_keyframe_yuv_filtered(vp8_payload, &img) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 decode/reconstruction/loopfilter failed\n");
		os_unmap_file(file);
		return 1;
	}

	OsFile fd = os_open_output(out_path);
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	int wrc = write_i420(fd, &img);
	const int close_rc = os_close(fd);

	if (wrc != 0 || close_rc != 0) {
		fmt_write_str(OS_STDERR, "error: write failed\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	yuv420_free(&img);
	os_unmap_file(file);
	return 0;
}

static int cmd_ppm(const char* in_path, const char* out_path) {
	ByteSpan file;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Yuv420Image img;
	// Match dwebp default output: filtered reconstruction.
	if (vp8_decode_reconstruct_keyframe_yuv_filtered(vp8_payload, &img) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 decode/reconstruction/loopfilter failed\n");
		os_unmap_file(file);
		return 1;
	}

	OsFile fd = os_open_output(out_path);
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	int wrc = yuv420_write_ppm_fd(fd, &img);
	const int close_rc = os_close(fd);

	if (wrc != 0 || close_rc != 0) {
		fmt_write_str(OS_STDERR, "error: PPM write failed\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	yuv420_free(&img);
	os_unmap_file(file);
	return 0;
}

static int cmd_ppm_stream(const char* in_path, int worker) {
#ifndef WEBP_HAVE_WORKER
	if (worker) {
		fmt_write_str(OS_STDERR, "error: -ppm-worker is not supported on this platform\n");
		return 2;
	}
#endif
	ByteSpan file;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}
	WebPContainer c;
	if (webp_parse_simple_lossy(file, &c) != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}
	ByteSpan vp8_payload = {file.data + c.vp8_chunk_offset, c.vp8_chunk_size};
	const int rc =
#ifdef WEBP_HAVE_WORKER
		worker ? vp8_write_ppm_worker_fd(OS_STDOUT, vp8_payload) :
#endif
		vp8_write_ppm_stream_fd(OS_STDOUT, vp8_payload);
	os_unmap_file(file);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: streaming PPM decode or write failed\n");
		return 1;
	}
	return 0;
}

static int cmd_png(const char* in_path, const char* out_path) {
	ByteSpan file;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Yuv420Image img;
	// Match dwebp default output: filtered reconstruction.
	if (vp8_decode_reconstruct_keyframe_yuv_filtered(vp8_payload, &img) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 decode/reconstruction/loopfilter failed\n");
		os_unmap_file(file);
		return 1;
	}

	OsFile fd = os_open_output(out_path);
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	int wrc = yuv420_write_png_fd(fd, &img);
	const int close_rc = os_close(fd);

	if (wrc != 0 || close_rc != 0) {
		fmt_write_str(OS_STDERR, "error: PNG write failed\n");
		yuv420_free(&img);
		os_unmap_file(file);
		return 1;
	}

	yuv420_free(&img);
	os_unmap_file(file);
	return 0;
}

static void print_profile_row(const char* kind, const char* name, uint64_t value) {
	fmt_write_str(OS_STDOUT, kind);
	fmt_write_str(OS_STDOUT, ",");
	fmt_write_str(OS_STDOUT, name);
	fmt_write_str(OS_STDOUT, ",");
	fmt_write_u64(OS_STDOUT, value);
	fmt_write_nl(OS_STDOUT);
}

static void print_profile_row_parts(const char* kind, const char* a, const char* b, const char* c, const char* d, uint64_t value) {
	fmt_write_str(OS_STDOUT, kind);
	fmt_write_str(OS_STDOUT, ",");
	fmt_write_str(OS_STDOUT, a);
	if (b) fmt_write_str(OS_STDOUT, b);
	if (c) fmt_write_str(OS_STDOUT, c);
	if (d) fmt_write_str(OS_STDOUT, d);
	fmt_write_str(OS_STDOUT, ",");
	fmt_write_u64(OS_STDOUT, value);
	fmt_write_nl(OS_STDOUT);
}

static int cmd_profile_stages(const char* in_path, const char* out_path) {
	uint64_t total_start = os_monotonic_raw_ns();
	uint64_t t0 = total_start;
	ByteSpan file;
	file.data = NULL;
	file.size = 0;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}
	uint64_t input_map_ns = os_monotonic_raw_ns() - t0;

	WebPContainer c;
	t0 = os_monotonic_raw_ns();
	int rc = webp_parse_simple_lossy(file, &c);
	uint64_t container_parse_ns = os_monotonic_raw_ns() - t0;
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Vp8KeyFrameHeader kf;
	t0 = os_monotonic_raw_ns();
	if (vp8_parse_keyframe_header(vp8_payload, &kf) != 0 || !kf.is_key_frame) {
		fmt_write_str(OS_STDERR, "error: VP8 key-frame header parse failed\n");
		os_unmap_file(file);
		return 1;
	}
	uint64_t keyframe_header_ns = os_monotonic_raw_ns() - t0;

	Vp8DecodedFrame decoded;
	t0 = os_monotonic_raw_ns();
	if (vp8_decode_decoded_frame(vp8_payload, &decoded) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 macroblock/token decode failed\n");
		os_unmap_file(file);
		return 1;
	}
	uint64_t entropy_token_decode_ns = os_monotonic_raw_ns() - t0;

	Yuv420Image unfiltered;
	t0 = os_monotonic_raw_ns();
	if (vp8_reconstruct_keyframe_yuv(&kf, &decoded, &unfiltered) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 reconstruction failed\n");
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	uint64_t reconstruct_ns = os_monotonic_raw_ns() - t0;

	Yuv420Image filtered;
	t0 = os_monotonic_raw_ns();
	if (vp8_reconstruct_keyframe_yuv_filtered(&kf, &decoded, &filtered) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 reconstruction/loopfilter failed\n");
		yuv420_free(&unfiltered);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	uint64_t reconstruct_loopfilter_ns = os_monotonic_raw_ns() - t0;
	uint64_t loopfilter_derived_ns = (reconstruct_loopfilter_ns > reconstruct_ns) ? (reconstruct_loopfilter_ns - reconstruct_ns) : 0;
	yuv420_free(&unfiltered);

	t0 = os_monotonic_raw_ns();
	OsFile fd = os_open_output(out_path);
	uint64_t output_open_ns = os_monotonic_raw_ns() - t0;
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&filtered);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}

	Yuv420PpmProfile ppm_profile;
	if (yuv420_write_ppm_fd_profiled(fd, &filtered, &ppm_profile) != 0) {
		fmt_write_str(OS_STDERR, "error: PPM write failed\n");
		(void)os_close(fd);
		yuv420_free(&filtered);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	t0 = os_monotonic_raw_ns();
	(void)os_close(fd);
	uint64_t output_close_ns = os_monotonic_raw_ns() - t0;

	uint64_t width = filtered.width;
	uint64_t height = filtered.height;
	yuv420_free(&filtered);
	vp8_decoded_frame_free(&decoded);
	os_unmap_file(file);
	uint64_t total_ns = os_monotonic_raw_ns() - total_start;

	fmt_write_str(OS_STDOUT, "kind,name,value_ns\n");
	print_profile_row("meta", "width", width);
	print_profile_row("meta", "height", height);
	print_profile_row("stage", "input_map", input_map_ns);
	print_profile_row("stage", "container_parse", container_parse_ns);
	print_profile_row("stage", "keyframe_header_parse", keyframe_header_ns);
	print_profile_row("stage", "entropy_token_decode", entropy_token_decode_ns);
	print_profile_row("stage", "reconstruction_idct_prediction", reconstruct_ns);
	print_profile_row("stage", "reconstruction_plus_loopfilter", reconstruct_loopfilter_ns);
	print_profile_row("stage", "loopfilter_derived", loopfilter_derived_ns);
	print_profile_row("stage", "output_open", output_open_ns);
	print_profile_row("stage", "ppm_header_write", ppm_profile.header_write_ns);
	print_profile_row("stage", "yuv_to_rgb_output_format", ppm_profile.yuv_to_rgb_ns);
	print_profile_row("stage", "ppm_pixel_writes", ppm_profile.pixel_write_ns);
	print_profile_row("stage", "ppm_output_total", ppm_profile.total_ns);
	print_profile_row("stage", "output_close", output_close_ns);
	print_profile_row("stage", "total_profiled", total_ns);
	return 0;
}

static int cmd_profile_micro(const char* in_path, const char* out_path) {
	uint64_t total_start = os_monotonic_raw_ns();
	ByteSpan file;
	file.data = NULL;
	file.size = 0;
	if (os_map_file_readonly(in_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	if (webp_parse_simple_lossy(file, &c) != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}
	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Vp8KeyFrameHeader kf;
	if (vp8_parse_keyframe_header(vp8_payload, &kf) != 0 || !kf.is_key_frame) {
		fmt_write_str(OS_STDERR, "error: VP8 key-frame header parse failed\n");
		os_unmap_file(file);
		return 1;
	}

	Vp8DecodedFrame decoded;
	Vp8EntropyProfile entropy_profile;
	uint64_t t0 = os_monotonic_raw_ns();
	if (vp8_decode_decoded_frame_profiled(vp8_payload, &decoded, &entropy_profile) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 profiled macroblock/token decode failed\n");
		os_unmap_file(file);
		return 1;
	}
	uint64_t entropy_total_ns = os_monotonic_raw_ns() - t0;

	Yuv420Image filtered;
	Vp8ReconProfile recon_profile;
	Vp8LoopfilterProfile loopfilter_profile;
	t0 = os_monotonic_raw_ns();
	if (vp8_reconstruct_keyframe_yuv_filtered_profiled(&kf, &decoded, &filtered, &recon_profile, &loopfilter_profile) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 profiled reconstruction/loopfilter failed\n");
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	uint64_t recon_loopfilter_total_ns = os_monotonic_raw_ns() - t0;

	t0 = os_monotonic_raw_ns();
	OsFile fd = os_open_output(out_path);
	if (fd == OS_INVALID_FILE) {
		fmt_write_str(OS_STDERR, "error: cannot open output file\n");
		yuv420_free(&filtered);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	Yuv420PpmProfile ppm_profile;
	if (yuv420_write_ppm_fd_profiled(fd, &filtered, &ppm_profile) != 0) {
		fmt_write_str(OS_STDERR, "error: PPM write failed\n");
		(void)os_close(fd);
		yuv420_free(&filtered);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}
	(void)os_close(fd);
	uint64_t output_total_ns = os_monotonic_raw_ns() - t0;

	uint64_t width = filtered.width;
	uint64_t height = filtered.height;
	yuv420_free(&filtered);
	uint64_t total_ns = os_monotonic_raw_ns() - total_start;

	fmt_write_str(OS_STDOUT, "kind,name,value\n");
	print_profile_row("meta", "width", width);
	print_profile_row("meta", "height", height);
	print_profile_row("stage_ns", "entropy_total_wall", entropy_total_ns);
	print_profile_row("stage_ns", "reconstruction_loopfilter_wall", recon_loopfilter_total_ns);
	print_profile_row("stage_ns", "ppm_output_wall", output_total_ns);
	print_profile_row("stage_ns", "total_profile_micro", total_ns);

	print_profile_row("entropy_ns", "part0_header", entropy_profile.part0_header_ns);
	print_profile_row("entropy_ns", "part0_mb_syntax", entropy_profile.part0_mb_syntax_ns);
	print_profile_row("entropy_ns", "part0_segment_read", entropy_profile.part0_segment_read_ns);
	print_profile_row("entropy_ns", "part0_skip_read", entropy_profile.part0_skip_read_ns);
	print_profile_row("entropy_ns", "part0_ymode_read", entropy_profile.part0_ymode_read_ns);
	print_profile_row("entropy_ns", "part0_bmode_read", entropy_profile.part0_bmode_read_ns);
	print_profile_row("entropy_ns", "part0_uvmode_read", entropy_profile.part0_uvmode_read_ns);
	print_profile_row("entropy_ns", "token_decode", entropy_profile.token_decode_ns);
	print_profile_row("entropy_ns", "token_tree", entropy_profile.token_tree_ns);
	print_profile_row("entropy_ns", "token_extra_bits", entropy_profile.token_extra_bits_ns);
	print_profile_row("entropy_ns", "token_sign_bits", entropy_profile.token_sign_bits_ns);
	print_profile_row("entropy_ns", "token_context_update", entropy_profile.token_context_update_ns);
	print_profile_row("entropy_count", "bool_refill_events", entropy_profile.bool_refill_events);
	print_profile_row("entropy_ns", "bool_refill_inclusive", entropy_profile.bool_refill_ns);
	static const char* const plane_names[4] = {"y", "y2", "u", "v"};
	static const char* const class_names[3] = {"zero", "dc_only", "has_ac"};
	for (int p = 0; p < 4; p++) {
		print_profile_row_parts("entropy_ns", "token_plane_", plane_names[p], NULL, NULL, entropy_profile.token_plane_ns[p]);
		for (int cidx = 0; cidx < 3; cidx++) {
			print_profile_row_parts("entropy_count", "token_block_", plane_names[p], "_", class_names[cidx],
			                        entropy_profile.token_block_class[p][cidx]);
		}
	}
	print_profile_row("entropy_count", "coeff_token_reads", decoded.stats.coeff_token_reads);
	print_profile_row("entropy_count", "coeff_token_path_bits", decoded.stats.coeff_token_path_bits);
	print_profile_row("entropy_count", "coeff_zero_tokens", decoded.stats.coeff_zero_tokens);
	print_profile_row("entropy_count", "coeff_one_tokens", decoded.stats.coeff_one_tokens);
	print_profile_row("entropy_count", "coeff_eob_tokens", decoded.stats.coeff_eob_tokens);
	print_profile_row("entropy_count", "coeff_extra_bits", decoded.stats.coeff_extra_bits);
	print_profile_row("entropy_count", "coeff_sign_bits", decoded.stats.coeff_sign_bits);
	print_profile_row("entropy_count", "coeff_context_updates", decoded.stats.coeff_context_updates);

	static const char* const ymode_names[5] = {"dc", "v", "h", "tm", "b_pred"};
	for (int i = 0; i < 5; i++) {
		print_profile_row_parts("recon_ns", "y_predict_", ymode_names[i], NULL, NULL, recon_profile.y_prediction_ns[i]);
		print_profile_row_parts("recon_count", "y_predict_", ymode_names[i], "_calls", NULL,
		                        recon_profile.y_prediction_calls[i]);
	}
	static const char* const uv_names[4] = {"dc", "v", "h", "tm"};
	for (int i = 0; i < 4; i++) {
		print_profile_row_parts("recon_ns", "uv_predict_", uv_names[i], NULL, NULL, recon_profile.uv_prediction_ns[i]);
		print_profile_row_parts("recon_count", "uv_predict_", uv_names[i], "_calls", NULL,
		                        recon_profile.uv_prediction_calls[i]);
	}
	static const char* const b_names[10] = {"b_dc", "b_tm", "b_ve", "b_he", "b_ld", "b_rd", "b_vr", "b_vl", "b_hd", "b_hu"};
	for (int i = 0; i < 10; i++) {
		print_profile_row_parts("recon_ns", "b_predict_", b_names[i], NULL, NULL, recon_profile.b_prediction_ns[i]);
		print_profile_row_parts("recon_count", "b_predict_", b_names[i], "_calls", NULL,
		                        recon_profile.b_prediction_calls[i]);
	}
	for (int i = 0; i < 3; i++) {
		print_profile_row_parts("recon_ns", "idct_", class_names[i], NULL, NULL, recon_profile.idct_ns[i]);
		print_profile_row_parts("recon_ns", "y2_wht_", class_names[i], NULL, NULL, recon_profile.y2_wht_ns[i]);
	}
	print_profile_row("recon_ns", "copy_block", recon_profile.copy_block_ns);
	print_profile_row("recon_ns", "add_constant", recon_profile.add_constant_ns);
	print_profile_row("recon_ns", "add_residue", recon_profile.add_residue_ns);
	print_profile_row("recon_count", "copy_block_calls", recon_profile.copy_block_calls);
	print_profile_row("recon_count", "add_constant_calls", recon_profile.add_constant_calls);
	print_profile_row("recon_count", "add_residue_calls", recon_profile.add_residue_calls);
	for (int p = 0; p < 4; p++) {
		for (int cidx = 0; cidx < 3; cidx++) {
			print_profile_row_parts("recon_count", "recon_block_", plane_names[p], "_", class_names[cidx],
			                        recon_profile.block_class[p][cidx]);
		}
	}

	print_profile_row("loopfilter_count", "disabled_or_skipped_mbs", loopfilter_profile.disabled_or_skipped_mbs);
#define PRINT_LF(field) print_profile_row("loopfilter_ns", #field, loopfilter_profile.field)
#define PRINT_LF_CALLS(field) print_profile_row("loopfilter_count", #field, loopfilter_profile.field)
	PRINT_LF(simple_vertical_mb_luma_ns);
	PRINT_LF(simple_vertical_sub_luma_ns);
	PRINT_LF(simple_horizontal_mb_luma_ns);
	PRINT_LF(simple_horizontal_sub_luma_ns);
	PRINT_LF(normal_vertical_mb_luma_ns);
	PRINT_LF(normal_vertical_mb_chroma_ns);
	PRINT_LF(normal_vertical_sub_luma_ns);
	PRINT_LF(normal_vertical_sub_chroma_ns);
	PRINT_LF(normal_horizontal_mb_luma_ns);
	PRINT_LF(normal_horizontal_mb_chroma_ns);
	PRINT_LF(normal_horizontal_sub_luma_ns);
	PRINT_LF(normal_horizontal_sub_chroma_ns);
	PRINT_LF_CALLS(simple_vertical_mb_luma_calls);
	PRINT_LF_CALLS(simple_vertical_sub_luma_calls);
	PRINT_LF_CALLS(simple_horizontal_mb_luma_calls);
	PRINT_LF_CALLS(simple_horizontal_sub_luma_calls);
	PRINT_LF_CALLS(normal_vertical_mb_luma_calls);
	PRINT_LF_CALLS(normal_vertical_mb_chroma_calls);
	PRINT_LF_CALLS(normal_vertical_sub_luma_calls);
	PRINT_LF_CALLS(normal_vertical_sub_chroma_calls);
	PRINT_LF_CALLS(normal_horizontal_mb_luma_calls);
	PRINT_LF_CALLS(normal_horizontal_mb_chroma_calls);
	PRINT_LF_CALLS(normal_horizontal_sub_luma_calls);
	PRINT_LF_CALLS(normal_horizontal_sub_chroma_calls);
#undef PRINT_LF
#undef PRINT_LF_CALLS

	print_profile_row("ppm_ns", "ppm_header_write", ppm_profile.header_write_ns);
	print_profile_row("ppm_ns", "yuv_to_rgb_output_format", ppm_profile.yuv_to_rgb_ns);
	print_profile_row("ppm_ns", "ppm_pixel_writes", ppm_profile.pixel_write_ns);
	print_profile_row("ppm_ns", "ppm_output_total", ppm_profile.total_ns);

	vp8_decoded_frame_free(&decoded);
	os_unmap_file(file);
	return 0;
}

static uint64_t u64_abs_diff_u8(uint8_t a, uint8_t b) { return (a >= b) ? (uint64_t)(a - b) : (uint64_t)(b - a); }

static int cmd_diff_mb(const char* webp_path, const char* oracle_i420_path) {
	ByteSpan file;
	if (os_map_file_readonly(webp_path, &file) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map file\n");
		return 1;
	}

	WebPContainer c;
	int rc = webp_parse_simple_lossy(file, &c);
	if (rc != 0) {
		fmt_write_str(OS_STDERR, "error: not a supported simple lossy WebP (RIFF/WEBP + single VP8 chunk)\n");
		os_unmap_file(file);
		return 1;
	}

	ByteSpan vp8_payload = {
		.data = file.data + c.vp8_chunk_offset,
		.size = c.vp8_chunk_size,
	};

	Vp8KeyFrameHeader kf;
	if (vp8_parse_keyframe_header(vp8_payload, &kf) != 0 || !kf.is_key_frame) {
		fmt_write_str(OS_STDERR, "error: VP8 key-frame header parse failed\n");
		os_unmap_file(file);
		return 1;
	}

	Vp8DecodedFrame decoded;
	if (vp8_decode_decoded_frame(vp8_payload, &decoded) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 macroblock/token decode failed\n");
		os_unmap_file(file);
		return 1;
	}

	Yuv420Image img;
	if (vp8_reconstruct_keyframe_yuv(&kf, &decoded, &img) != 0) {
		fmt_write_str(OS_STDERR, "error: VP8 reconstruction failed\n");
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}

	ByteSpan oracle;
	if (os_map_file_readonly(oracle_i420_path, &oracle) != 0) {
		fmt_write_str(OS_STDERR, "error: cannot open/map oracle i420\n");
		yuv420_free(&img);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}

	size_t ysz = (size_t)img.stride_y * (size_t)img.height;
	size_t uvh = (size_t)((img.height + 1u) / 2u);
	size_t uvsz = (size_t)img.stride_uv * uvh;
	size_t expected = ysz + 2u * uvsz;
	if (oracle.size != expected) {
		fmt_write_str(OS_STDERR, "error: oracle size mismatch (expected ");
		fmt_write_size(OS_STDERR, expected);
		fmt_write_str(OS_STDERR, ", got ");
		fmt_write_size(OS_STDERR, oracle.size);
		fmt_write_str(OS_STDERR, ")\n");
		os_unmap_file(oracle);
		yuv420_free(&img);
		vp8_decoded_frame_free(&decoded);
		os_unmap_file(file);
		return 1;
	}

	const uint8_t* oy = oracle.data;
	const uint8_t* ou = oracle.data + ysz;
	const uint8_t* ov = oracle.data + ysz + uvsz;

	uint64_t sad_y[4] = {0, 0, 0, 0};
	uint64_t sad_u[4] = {0, 0, 0, 0};
	uint64_t sad_v[4] = {0, 0, 0, 0};
	uint32_t cnt[4] = {0, 0, 0, 0};
	uint64_t sad_y_all = 0, sad_u_all = 0, sad_v_all = 0;

	uint32_t mb_cols = decoded.mb_cols;
	uint32_t mb_rows = decoded.mb_rows;
	uint32_t cw = (img.width + 1u) / 2u;
	uint32_t ch = (img.height + 1u) / 2u;

	for (uint32_t mb_r = 0; mb_r < mb_rows; mb_r++) {
		for (uint32_t mb_c = 0; mb_c < mb_cols; mb_c++) {
			uint32_t mb = mb_r * mb_cols + mb_c;
			uint32_t seg = decoded.segmentation_enabled ? (uint32_t)(decoded.segment_id[mb] & 3u) : 0u;
			if (seg > 3u) seg = 0u;
			cnt[seg]++;

			uint32_t x = mb_c * 16u;
			uint32_t y = mb_r * 16u;
			uint32_t xe = x + 16u;
			uint32_t ye = y + 16u;
			if (xe > img.width) xe = img.width;
			if (ye > img.height) ye = img.height;
			for (uint32_t yy = y; yy < ye; yy++) {
				for (uint32_t xx = x; xx < xe; xx++) {
					uint8_t a = img.y[yy * img.stride_y + xx];
					uint8_t b = oy[yy * img.stride_y + xx];
					uint64_t d = u64_abs_diff_u8(a, b);
					sad_y[seg] += d;
					sad_y_all += d;
				}
			}

			uint32_t cx = mb_c * 8u;
			uint32_t cy = mb_r * 8u;
			uint32_t cxe = cx + 8u;
			uint32_t cye = cy + 8u;
			if (cxe > cw) cxe = cw;
			if (cye > ch) cye = ch;
			for (uint32_t yy = cy; yy < cye; yy++) {
				for (uint32_t xx = cx; xx < cxe; xx++) {
					uint8_t au = img.u[yy * img.stride_uv + xx];
					uint8_t bu = ou[yy * img.stride_uv + xx];
					uint8_t av = img.v[yy * img.stride_uv + xx];
					uint8_t bv = ov[yy * img.stride_uv + xx];
					uint64_t du = u64_abs_diff_u8(au, bu);
					uint64_t dv = u64_abs_diff_u8(av, bv);
					sad_u[seg] += du;
					sad_v[seg] += dv;
					sad_u_all += du;
					sad_v_all += dv;
				}
			}
		}
	}

	fmt_write_str(OS_STDOUT, "File: ");
	fmt_write_str(OS_STDOUT, webp_path);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "Oracle: ");
	fmt_write_str(OS_STDOUT, oracle_i420_path);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "Dims: ");
	fmt_write_u32(OS_STDOUT, img.width);
	fmt_write_str(OS_STDOUT, "x");
	fmt_write_u32(OS_STDOUT, img.height);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "Segmentation enabled: ");
	fmt_write_u32(OS_STDOUT, decoded.segmentation_enabled);
	fmt_write_nl(OS_STDOUT);
	fmt_write_str(OS_STDOUT, "Total SAD (Y/U/V): ");
	fmt_write_u64(OS_STDOUT, sad_y_all);
	fmt_write_str(OS_STDOUT, " /");
	fmt_write_u64(OS_STDOUT, sad_u_all);
	fmt_write_str(OS_STDOUT, " /");
	fmt_write_u64(OS_STDOUT, sad_v_all);
	fmt_write_nl(OS_STDOUT);

	for (uint32_t s = 0; s < 4; s++) {
		if (cnt[s] == 0) continue;
		fmt_write_str(OS_STDOUT, "  seg ");
		fmt_write_u32(OS_STDOUT, s);
		fmt_write_str(OS_STDOUT, ": mbs=");
		fmt_write_u32(OS_STDOUT, cnt[s]);
		fmt_write_str(OS_STDOUT, " sad(Y/U/V)=");
		fmt_write_u64(OS_STDOUT, sad_y[s]);
		fmt_write_str(OS_STDOUT, "/");
		fmt_write_u64(OS_STDOUT, sad_u[s]);
		fmt_write_str(OS_STDOUT, "/");
		fmt_write_u64(OS_STDOUT, sad_v[s]);
		fmt_write_nl(OS_STDOUT);
	}

	os_unmap_file(oracle);
	yuv420_free(&img);
	vp8_decoded_frame_free(&decoded);
	os_unmap_file(file);
	return 0;
}

int main(int argc, char** argv) {
	if (argc < 3) {
		usage();
		return 2;
	}
	if (strcmp(argv[1], "-profile_stages") == 0) {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_profile_stages(argv[2], argv[3]);
	}
	if (strcmp(argv[1], "-profile_micro") == 0) {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_profile_micro(argv[2], argv[3]);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'i' && argv[1][2] == 'n' && argv[1][3] == 'f' &&
	    argv[1][4] == 'o' && argv[1][5] == '\0') {
		if (argc != 3) {
			usage();
			return 2;
		}
		return cmd_info(argv[2]);
	}

	if (argv[1][0] == '-' && argv[1][1] == 'p' && argv[1][2] == 'r' && argv[1][3] == 'o' &&
	    argv[1][4] == 'b' && argv[1][5] == 'e' && argv[1][6] == '\0') {
		if (argc != 3) {
			usage();
			return 2;
		}
		return cmd_probe(argv[2]);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'd' && argv[1][2] == 'u' && argv[1][3] == 'm' &&
	    argv[1][4] == 'p' && argv[1][5] == '_' && argv[1][6] == 'm' && argv[1][7] == 'b' &&
	    argv[1][8] == '\0') {
		uint32_t mb_index = 0;
		if (argc == 4 && strcmp(argv[3], "csv") == 0) return cmd_dump_mb(argv[2], 0, 1);
		if (argc == 4 && strcmp(argv[3], "probs") == 0) return cmd_dump_mb(argv[2], 0, 2);
		if (argc == 4) {
			mb_index = (uint32_t)strtoul(argv[3], NULL, 10);
		} else if (argc != 3) {
			usage();
			return 2;
		}
		return cmd_dump_mb(argv[2], mb_index, 0);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'y' && argv[1][2] == 'u' && argv[1][3] == 'v' && argv[1][4] == '\0') {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_yuv(argv[2], argv[3]);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'y' && argv[1][2] == 'u' && argv[1][3] == 'v' && argv[1][4] == 'f' &&
	    argv[1][5] == '\0') {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_yuvf(argv[2], argv[3]);
	}

	if (argv[1][0] == '-' && argv[1][1] == 'p' && argv[1][2] == 'p' && argv[1][3] == 'm' && argv[1][4] == '\0') {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_ppm(argv[2], argv[3]);
	}
	if (strcmp(argv[1], "-ppm-stream") == 0 || strcmp(argv[1], "-ppm-worker") == 0) {
		if (argc != 3) {
			usage();
			return 2;
		}
		return cmd_ppm_stream(argv[2], strcmp(argv[1], "-ppm-worker") == 0);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'p' && argv[1][2] == 'n' && argv[1][3] == 'g' && argv[1][4] == '\0') {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_png(argv[2], argv[3]);
	}
	if (argv[1][0] == '-' && argv[1][1] == 'd' && argv[1][2] == 'i' && argv[1][3] == 'f' && argv[1][4] == 'f' &&
	    argv[1][5] == '_' && argv[1][6] == 'm' && argv[1][7] == 'b' && argv[1][8] == '\0') {
		if (argc != 4) {
			usage();
			return 2;
		}
		return cmd_diff_mb(argv[2], argv[3]);
	}
	(void)errno;
	usage();
	return 2;
}
