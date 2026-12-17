#include "enc_segmentation.h"

#include "enc_pad.h"

#include <errno.h>
#include <stdlib.h>

uint16_t enc_vp8_luma_activity(const EncYuv420Image* yuv, uint32_t x, uint32_t y) {
	const uint32_t w = yuv->width - x < 16u ? yuv->width - x : 16u;
	const uint32_t h = yuv->height - y < 16u ? yuv->height - y : 16u;
	uint32_t energy = 0;
	// Local mean removal keeps a broad contrast change from dominating activity.
	for (uint32_t by = 0; by < h; by += 4u) {
		const uint32_t bh = h - by < 4u ? h - by : 4u;
		for (uint32_t bx = 0; bx < w; bx += 4u) {
			const uint32_t bw = w - bx < 4u ? w - bx : 4u;
			uint32_t sum = 0, squares = 0;
			for (uint32_t r = 0; r < bh; r++) {
				const uint8_t* row = yuv->y + (size_t)(y + by + r) * yuv->y_stride + x + bx;
				for (uint32_t c = 0; c < bw; c++) {
					const uint32_t v = row[c];
					sum += v;
					squares += v * v;
				}
			}
			energy += squares - sum * sum / (bw * bh);
		}
	}
	return (uint16_t)(energy / (w * h));
}

static uint32_t chroma_detail(const EncYuv420Image* yuv, uint32_t x, uint32_t y) {
	const uint32_t width = (yuv->width + 1u) / 2u, height = (yuv->height + 1u) / 2u;
	const uint32_t w = width - x < 8u ? width - x : 8u, h = height - y < 8u ? height - y : 8u;
	uint32_t energy = 0;
	for (unsigned p = 0; p < 2; p++) {
		const uint8_t* plane = p ? yuv->v : yuv->u;
		for (uint32_t r = 0; r < h; r++) {
			const uint8_t* row = plane + (size_t)(y + r) * yuv->uv_stride + x;
			for (uint32_t c = 0; c < w; c++) {
				const int dx = c ? row[c] - row[c - 1] : 0;
				const int dy = r ? row[c] - (row - yuv->uv_stride)[c] : 0;
				energy += (uint32_t)(dx * dx + dy * dy);
			}
		}
	}
	return energy / (4u * w * h);
}

static unsigned magnitude(int v) { return (unsigned)(v < 0 ? -v : v); }

EncPhotoFeatures enc_photo_features(const EncYuv420Image* yuv, uint32_t x, uint32_t y) {
	const unsigned w = yuv->width - x < 16 ? yuv->width - x : 16;
	const unsigned h = yuv->height - y < 16 ? yuv->height - y : 16;
	unsigned sum = 0, dx = 0, dy = 0, high = 0, residual = 0;
	for (unsigned r = 0; r < h; r++) {
		const uint8_t* row = yuv->y + (size_t)(y + r) * yuv->y_stride + x;
		const uint8_t* prev = r ? row - yuv->y_stride : row;
		for (unsigned c = 0; c < w; c++) {
			const int v = row[c], left = c ? row[c - 1] : v;
			sum += v;
			dx += magnitude(v - left);
			dy += magnitude(v - prev[c]);
			if (r && c) {
				high += magnitude(v - left - prev[c] + prev[c - 1]);
				residual += magnitude(v - ((left + prev[c] + 1) >> 1));
			}
		}
	}
	const unsigned n = w * h, inner = w > 1 && h > 1 ? (w - 1) * (h - 1) : 1;
	return (EncPhotoFeatures){enc_vp8_luma_activity(yuv, x, y), sum / n, (dx + dy) / n,
	    magnitude((int)dx - (int)dy) * 256 / (dx + dy + 1), high / inner, residual / inner,
	    chroma_detail(yuv, x / 2, y / 2)};
}

static uint8_t probability(size_t zeros, size_t total) {
	if (!total) return 255;
	const size_t prob = (zeros * 256u + total / 2u) / total;
	return (uint8_t)(prob == 0 ? 1 : prob > 255 ? 255 : prob);
}

enum { LUMA, DETAIL, DARK_EDGES };

static int build_segmentation(const EncYuv420Image* yuv, int qindex, int detail, int strength, int classes, int smooth,
                              EncVp8Segmentation* out) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	*out = (EncVp8Segmentation){0};
	if (classes < 2 || classes > 4 || !yuv || !yuv->y || yuv->y_stride < yuv->width || qindex < 0 || qindex > 127 || strength < 0 ||
	    (detail && (!yuv->u || !yuv->v || yuv->uv_stride < (yuv->width + 1u) / 2u))) {
		errno = EINVAL;
		return -1;
	}
	uint32_t cols, rows;
	if (enc_vp8_mb_grid(yuv->width, yuv->height, &cols, &rows) != 0) return -1;
	const size_t count = (size_t)cols * rows;
	if (strength > qindex) strength = qindex;
	if (strength > 127 - qindex) strength = 127 - qindex;
	if (strength == 0 || count == 1) return 0;

	uint16_t* variance = malloc(count * sizeof(*variance));
	if (!variance) {
		errno = ENOMEM;
		return -1;
	}
	uint64_t total = 0;
	for (uint32_t r = 0; r < rows; r++) {
		for (uint32_t c = 0; c < cols; c++) {
			uint16_t v;
			if (detail == DARK_EDGES) {
				// In low-key photos, preserve foreground contours rather than flat backgrounds.
				const EncPhotoFeatures f = enc_photo_features(yuv, c * 16u, r * 16u);
				v = f.chroma < 8 && (f.gradient < 4 || f.mean < 64);
			} else if (classes > 2) {
				const EncPhotoFeatures f = enc_photo_features(yuv, c * 16u, r * 16u);
				v = (uint16_t)(f.activity * 256u / (256u + f.chroma + f.direction));
			} else {
				v = enc_vp8_luma_activity(yuv, c * 16u, r * 16u);
			}
			if (detail == DETAIL && classes == 2) {
				// Do not give coarse quantizers to sharp chroma edges with little luma contrast.
				v = (uint16_t)(v * 256u / (256u + chroma_detail(yuv, c * 8u, r * 8u)));
			}
			variance[(size_t)r * cols + c] = v;
			total += v;
		}
	}
	const uint16_t threshold = (uint16_t)(total / count);
	uint8_t* ids = malloc(count);
	if (!ids) {
		free(variance);
		errno = ENOMEM;
		return -1;
	}
	size_t groups[4] = {0}, hist[4] = {0};
	for (size_t i = 0; i < count; i++) {
		const unsigned v = variance[i];
		ids[i] = classes == 2 ? v > threshold :
		    (v > threshold / 2u) + (v > threshold * 2u) + (classes == 4 && v > threshold);
		// Consult the original map, not already smoothed neighbours.
		if (smooth && classes == 2 && i >= cols && i + cols < count && i % cols && i % cols + 1 < cols &&
		    v * 4 >= threshold * 3u && v * 4 <= threshold * 5u) {
			const int neighbours = (variance[i - 1] > threshold) + (variance[i + 1] > threshold) +
			    (variance[i - cols] > threshold) + (variance[i + cols] > threshold);
			if (neighbours == 0 || neighbours == 4) ids[i] = neighbours == 4;
		}
		groups[ids[i]]++;
	}
	free(variance);
	uint8_t remap[4] = {0};
	int8_t dq[4] = {0};
	unsigned used = 0;
	for (int k = 0; k < classes; k++) {
		if (!groups[k]) continue;
		const int delta = detail == DARK_EDGES ? (k ? strength / 3 : -strength) :
		    (2 * k - classes + 1) * strength / (classes - 1);
		if (!used || dq[used - 1] != delta) dq[used++] = (int8_t)delta;
		remap[k] = (uint8_t)(used - 1);
		hist[used - 1] += groups[k];
	}
	if (used < 2) {
		free(ids);
		return 0;
	}
	if (used < (unsigned)classes) {
		for (size_t i = 0; i < count; i++) ids[i] = remap[ids[i]];
	}
	const size_t left = hist[0] + hist[1];
	*out = (EncVp8Segmentation){
		.ids = ids,
		.count = count,
		.dq = {dq[0], dq[1], dq[2], dq[3]},
		.prob = {probability(left, count), probability(hist[0], left), probability(hist[2], count - left)},
	};
	return 0;
}

int enc_vp8_segmentation_from_luma(const EncYuv420Image* yuv, int qindex, EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, LUMA, 4, 2, 0, out);
}

int enc_vp8_segmentation_from_detail(const EncYuv420Image* yuv, int qindex, int strength, EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, DETAIL, strength, 2, 0, out);
}

int enc_vp8_segmentation_dark_edges(const EncYuv420Image* yuv, int qindex, int strength, EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, DARK_EDGES, strength, 2, 0, out);
}

int enc_vp8_segmentation_classes(const EncYuv420Image* yuv, int qindex, int strength, int classes, int smooth,
                                 EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, DETAIL, strength, classes, smooth, out);
}
