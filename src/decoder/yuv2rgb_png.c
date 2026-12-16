#include "yuv2rgb_png.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <errno.h>

#include "../arch/png_checksums.h"
#include "../common/os.h"
#include "../vp8/vp8_yuv_rgb.h"

#define PNG_SET_ERRNO(e) (errno = (e))

static void upsample_rgb_line_pair(const uint8_t* top_y, const uint8_t* bottom_y, const uint8_t* top_u,
                                   const uint8_t* top_v, const uint8_t* cur_u, const uint8_t* cur_v,
                                   uint8_t* top_dst, uint8_t* bottom_dst, uint32_t len) {
	vp8_upsample_rgb_line_pair(top_y, bottom_y, top_u, top_v, cur_u, cur_v, top_dst, bottom_dst, len);
}

static inline uint32_t be32(uint32_t x) {
	return ((x & 0x000000FFu) << 24) | ((x & 0x0000FF00u) << 8) | ((x & 0x00FF0000u) >> 8) | ((x & 0xFF000000u) >> 24);
}

static int write_chunk(OsFile fd, const char type[4], const uint8_t* data, uint32_t len) {
	uint8_t hdr[8];
	uint32_t len_be = be32(len);
	memcpy(hdr + 0, &len_be, 4);
	memcpy(hdr + 4, type, 4);
	if (os_write_all(fd, hdr, sizeof(hdr)) != 0) return -1;
	if (len != 0 && os_write_all(fd, data, len) != 0) return -1;
	uint32_t crc = 0;
	crc = crc32_update(crc, (const uint8_t*)type, 4);
	if (len != 0) crc = crc32_update(crc, data, len);
	uint32_t crc_be = be32(crc);
	if (os_write_all(fd, &crc_be, 4) != 0) return -1;
	return 0;
}

#define PNG_IDAT_BUF_SIZE 262144u

typedef struct {
	OsFile fd;
	uint32_t crc;
	uint8_t* buf;
	size_t used;
	uint64_t raw_left;
	uint32_t block_left;
} PngIdatWriter;

static int png_idat_flush(PngIdatWriter* w) {
	if (w->used == 0) return 0;
	if (os_write_all(w->fd, w->buf, w->used) != 0) return -1;
	w->used = 0;
	return 0;
}

static int png_idat_write(PngIdatWriter* w, const void* data, size_t len) {
	const uint8_t* p = (const uint8_t*)data;
	if (len == 0) return 0;
	w->crc = crc32_update(w->crc, p, len);
	while (len > 0) {
		if (w->used == 0 && len >= PNG_IDAT_BUF_SIZE) {
			if (os_write_all(w->fd, p, PNG_IDAT_BUF_SIZE) != 0) return -1;
			p += PNG_IDAT_BUF_SIZE;
			len -= PNG_IDAT_BUF_SIZE;
			continue;
		}
		const size_t space = PNG_IDAT_BUF_SIZE - w->used;
		const size_t n = (len < space) ? len : space;
		memcpy(w->buf + w->used, p, n);
		w->used += n;
		p += n;
		len -= n;
		if (w->used == PNG_IDAT_BUF_SIZE && png_idat_flush(w) != 0) return -1;
	}
	return 0;
}

static int png_idat_write_raw_payload(PngIdatWriter* w,
                                      uint32_t* ad_a,
                                      uint32_t* ad_b,
                                      const uint8_t* data,
                                      size_t len) {
	const uint8_t* p = data;
	if (len == 0) return 0;
	crc32_adler32_update(&w->crc, ad_a, ad_b, p, len);
	while (len > 0) {
		if (w->used == 0 && len >= PNG_IDAT_BUF_SIZE) {
			if (os_write_all(w->fd, p, PNG_IDAT_BUF_SIZE) != 0) return -1;
			p += PNG_IDAT_BUF_SIZE;
			len -= PNG_IDAT_BUF_SIZE;
			continue;
		}
		const size_t space = PNG_IDAT_BUF_SIZE - w->used;
		const size_t n = (len < space) ? len : space;
		memcpy(w->buf + w->used, p, n);
		w->used += n;
		p += n;
		len -= n;
		if (w->used == PNG_IDAT_BUF_SIZE && png_idat_flush(w) != 0) return -1;
	}
	return 0;
}

static int png_write_stored_header(PngIdatWriter* w, uint32_t len, uint8_t bfinal) {
	uint8_t hdr[5];
	hdr[0] = bfinal;
	hdr[1] = (uint8_t)(len & 0xFFu);
	hdr[2] = (uint8_t)((len >> 8) & 0xFFu);
	const uint16_t nlen = (uint16_t)~(uint16_t)len;
	hdr[3] = (uint8_t)(nlen & 0xFFu);
	hdr[4] = (uint8_t)((nlen >> 8) & 0xFFu);
	return png_idat_write(w, hdr, sizeof(hdr));
}

static int png_start_stored_block(PngIdatWriter* w) {
	const uint32_t block_len = (w->raw_left > 65535u) ? 65535u : (uint32_t)w->raw_left;
	const uint8_t bfinal = (w->raw_left == (uint64_t)block_len) ? 1u : 0u;
	if (png_write_stored_header(w, block_len, bfinal) != 0) return -1;
	w->block_left = block_len;
	return 0;
}

// Stored DEFLATE blocks may span PNG scanlines; packing the raw scanline stream into
// 64 KiB blocks avoids per-row block headers while preserving filter-0 RGB bytes.
static int png_write_raw_bytes(PngIdatWriter* w,
                               uint32_t* ad_a,
                               uint32_t* ad_b,
                               const uint8_t* data,
                               size_t len) {
	if ((uint64_t)len > w->raw_left) {
		PNG_SET_ERRNO(EINVAL);
		return -1;
	}
	while (len > 0) {
		if (w->block_left == 0) {
			if (png_start_stored_block(w) != 0) return -1;
		}
		const size_t n = (len < (size_t)w->block_left) ? len : (size_t)w->block_left;
		if (png_idat_write_raw_payload(w, ad_a, ad_b, data, n) != 0) return -1;
		data += n;
		len -= n;
		w->block_left -= (uint32_t)n;
		w->raw_left -= (uint64_t)n;
	}
	return 0;
}

static int png_reserve_contiguous_raw(PngIdatWriter* w, size_t len, uint8_t** out) {
	*out = NULL;
	if ((uint64_t)len > w->raw_left) {
		PNG_SET_ERRNO(EINVAL);
		return -1;
	}
	if (len == 0) return 0;
	if (w->block_left == 0 && png_start_stored_block(w) != 0) return -1;
	if (len > (size_t)w->block_left || len > PNG_IDAT_BUF_SIZE) return 0;
	if (PNG_IDAT_BUF_SIZE - w->used < len && png_idat_flush(w) != 0) return -1;
	*out = w->buf + w->used;
	return 0;
}

static int png_commit_contiguous_raw(PngIdatWriter* w, uint32_t* ad_a, uint32_t* ad_b, size_t len) {
	crc32_adler32_update(&w->crc, ad_a, ad_b, w->buf + w->used, len);
	w->used += len;
	w->block_left -= (uint32_t)len;
	w->raw_left -= (uint64_t)len;
	if (w->used == PNG_IDAT_BUF_SIZE && png_idat_flush(w) != 0) return -1;
	return 0;
}

int yuv420_write_png_fd(OsFile fd, const Yuv420Image* img) {
	if (fd == OS_INVALID_FILE || !img || !img->y || !img->u || !img->v) {
		PNG_SET_ERRNO(EINVAL);
		return -1;
	}
	if (img->width == 0 || img->height == 0) {
		PNG_SET_ERRNO(EINVAL);
		return -1;
	}

	// PNG signature.
	static const uint8_t sig[8] = {0x89u, 'P', 'N', 'G', 0x0Du, 0x0Au, 0x1Au, 0x0Au};
	if (os_write_all(fd, sig, sizeof(sig)) != 0) return -1;

	// IHDR.
	uint8_t ihdr[13];
	uint32_t w_be = be32(img->width);
	uint32_t h_be = be32(img->height);
	memcpy(ihdr + 0, &w_be, 4);
	memcpy(ihdr + 4, &h_be, 4);
	ihdr[8] = 8;  // bit depth
	ihdr[9] = 2;  // color type: truecolor (RGB)
	ihdr[10] = 0; // compression
	ihdr[11] = 0; // filter
	ihdr[12] = 0; // interlace
	if (write_chunk(fd, "IHDR", ihdr, sizeof(ihdr)) != 0) return -1;

	if (img->width > (UINT32_MAX - 1u) / 3u) {
		PNG_SET_ERRNO(EFBIG);
		return -1;
	}
	const uint32_t row_bytes = img->width * 3u;
	const uint32_t scanline_bytes = 1u + row_bytes; // filter byte + RGB
	const uint64_t raw_size64 = (uint64_t)img->height * (uint64_t)scanline_bytes;
	if (raw_size64 > 0x7FFFFFFFu) {
		PNG_SET_ERRNO(EFBIG);
		return -1;
	}
	const uint64_t blocks = (raw_size64 + 65534u) / 65535u;
	const uint64_t zsize64 = 2u + raw_size64 + blocks * 5u + 4u;
	if (zsize64 > 0xFFFFFFFFu) {
		PNG_SET_ERRNO(EFBIG);
		return -1;
	}
	uint8_t* rows = (uint8_t*)malloc((size_t)scanline_bytes * 2u);
	uint8_t* idat_buf = (uint8_t*)malloc(PNG_IDAT_BUF_SIZE);
	if (!rows || !idat_buf) {
		free(rows);
		free(idat_buf);
		PNG_SET_ERRNO(ENOMEM);
		return -1;
	}
	uint8_t* top_scanline = rows;
	uint8_t* bottom_scanline = rows + scanline_bytes;
	uint8_t* top_row = top_scanline + 1u;
	uint8_t* bottom_row = bottom_scanline + 1u;
	top_scanline[0] = 0;
	bottom_scanline[0] = 0;

	uint8_t idat_hdr[8];
	uint32_t idat_len_be = be32((uint32_t)zsize64);
	memcpy(idat_hdr + 0, &idat_len_be, 4);
	memcpy(idat_hdr + 4, "IDAT", 4);
	if (os_write_all(fd, idat_hdr, sizeof(idat_hdr)) != 0) {
		free(rows);
		free(idat_buf);
		return -1;
	}

	PngIdatWriter idat = {
		.fd = fd,
		.crc = crc32_update(0, (const uint8_t*)"IDAT", 4),
		.buf = idat_buf,
		.used = 0,
		.raw_left = raw_size64,
		.block_left = 0,
	};

	uint32_t ad_a = 1u;
	uint32_t ad_b = 0u;

	// zlib header: 0x78 0x01 (no compression / fastest).
	static const uint8_t zlib_header[2] = {0x78u, 0x01u};
	if (png_idat_write(&idat, zlib_header, sizeof(zlib_header)) != 0) goto idat_error;

	{
		const uint8_t* y0 = img->y;
		const uint8_t* u0 = img->u;
		const uint8_t* v0 = img->v;
		uint8_t* scanline = NULL;
		if (png_reserve_contiguous_raw(&idat, scanline_bytes, &scanline) != 0) goto idat_error;
		if (scanline != NULL) {
			scanline[0] = 0;
			upsample_rgb_line_pair(y0, NULL, u0, v0, u0, v0, scanline + 1u, NULL, img->width);
			if (png_commit_contiguous_raw(&idat, &ad_a, &ad_b, scanline_bytes) != 0) goto idat_error;
		} else {
			upsample_rgb_line_pair(y0, NULL, u0, v0, u0, v0, top_row, NULL, img->width);
			if (png_write_raw_bytes(&idat, &ad_a, &ad_b, top_scanline, scanline_bytes) != 0) goto idat_error;
		}
	}

	const uint32_t ch = (img->height + 1u) >> 1;
	for (uint32_t y = 1; y < img->height; y += 2u) {
		const uint8_t* top_y = img->y + (size_t)y * img->stride_y;
		const uint8_t* bottom_y = (y + 1u < img->height) ? (img->y + (size_t)(y + 1u) * img->stride_y) : NULL;

		const uint32_t top_cy = y >> 1;
		const uint32_t cur_cy = (top_cy + 1u < ch) ? (top_cy + 1u) : (ch - 1u);
		const uint8_t* top_u = img->u + (size_t)top_cy * img->stride_uv;
		const uint8_t* top_v = img->v + (size_t)top_cy * img->stride_uv;
		const uint8_t* cur_u = img->u + (size_t)cur_cy * img->stride_uv;
		const uint8_t* cur_v = img->v + (size_t)cur_cy * img->stride_uv;

		const size_t out_bytes = bottom_y != NULL ? (size_t)scanline_bytes * 2u : (size_t)scanline_bytes;
		uint8_t* scanlines = NULL;
		if (png_reserve_contiguous_raw(&idat, out_bytes, &scanlines) != 0) goto idat_error;
		if (scanlines != NULL) {
			scanlines[0] = 0;
			if (bottom_y != NULL) scanlines[scanline_bytes] = 0;
			upsample_rgb_line_pair(top_y, bottom_y, top_u, top_v, cur_u, cur_v,
			                       scanlines + 1u,
			                       bottom_y != NULL ? scanlines + scanline_bytes + 1u : NULL,
			                       img->width);
			if (png_commit_contiguous_raw(&idat, &ad_a, &ad_b, out_bytes) != 0) goto idat_error;
		} else {
			upsample_rgb_line_pair(top_y, bottom_y, top_u, top_v, cur_u, cur_v, top_row, bottom_row, img->width);
			if (png_write_raw_bytes(&idat, &ad_a, &ad_b, top_scanline, out_bytes) != 0) goto idat_error;
		}
	}
	if (idat.raw_left != 0 || idat.block_left != 0) {
		PNG_SET_ERRNO(EINVAL);
		goto idat_error;
	}

	const uint32_t adler = (ad_b << 16) | ad_a;
	const uint32_t adler_be = be32(adler);
	if (png_idat_write(&idat, &adler_be, 4) != 0) goto idat_error;
	if (png_idat_flush(&idat) != 0) goto idat_error;

	const uint32_t idat_crc_be = be32(idat.crc);
	if (os_write_all(fd, &idat_crc_be, 4) != 0) goto idat_error;
	free(rows);
	free(idat_buf);

	// IEND
	if (write_chunk(fd, "IEND", NULL, 0) != 0) return -1;
	return 0;

idat_error:
	free(rows);
	free(idat_buf);
	return -1;
}
