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

static int build_segmentation(const EncYuv420Image* yuv, int qindex, int detail, int strength, EncVp8Segmentation* out) {
	if (!out) {
		errno = EINVAL;
		return -1;
	}
	*out = (EncVp8Segmentation){0};
	if (!yuv || !yuv->y || yuv->y_stride < yuv->width || qindex < 0 || qindex > 127 || strength < 0 ||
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
			uint16_t v = enc_vp8_luma_activity(yuv, c * 16u, r * 16u);
			if (detail) {
				// Do not give coarse quantizers to sharp chroma edges with little luma contrast.
				v = (uint16_t)(v * 256u / (256u + chroma_detail(yuv, c * 8u, r * 8u)));
			}
			variance[(size_t)r * cols + c] = v;
			total += v;
		}
	}
	const uint16_t threshold = (uint16_t)(total / count);
	size_t flat = 0;
	for (size_t i = 0; i < count; i++) flat += variance[i] <= threshold;
	if (flat == count) {
		free(variance);
		return 0;
	}

	uint8_t* ids = malloc(count);
	if (!ids) {
		free(variance);
		errno = ENOMEM;
		return -1;
	}
	for (size_t i = 0; i < count; i++) ids[i] = variance[i] > threshold;
	free(variance);

	const size_t prob = (flat * 256u + count / 2u) / count;
	*out = (EncVp8Segmentation){
		.ids = ids,
		.count = count,
		.dq = {(int8_t)-strength, (int8_t)strength},
		.prob_flat = (uint8_t)(prob == 0 ? 1 : prob > 255 ? 255 : prob),
	};
	return 0;
}

int enc_vp8_segmentation_from_luma(const EncYuv420Image* yuv, int qindex, EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, 0, 4, out);
}

int enc_vp8_segmentation_from_detail(const EncYuv420Image* yuv, int qindex, int strength, EncVp8Segmentation* out) {
	return build_segmentation(yuv, qindex, 1, strength, out);
}
