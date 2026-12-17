#include "../src/common/os.h"
#include "../src/encoder/enc_png.h"
#include "../src/encoder/enc_rgb_to_yuv.h"
#include "../src/vp8/vp8_yuv_rgb.h"

#include <stdlib.h>
#include <string.h>

// Test stream: planar I420 followed by RGB8 after decoder upsampling.
static int write_conversion(const EncYuv420Image* im) {
	const uint32_t w = im->width, h = im->height;
	const uint32_t cw = (w + 1) / 2, ch = (h + 1) / 2;
	if (os_write_rows(OS_STDOUT, im->y, w, h, im->y_stride) ||
	    os_write_rows(OS_STDOUT, im->u, cw, ch, im->uv_stride) ||
	    os_write_rows(OS_STDOUT, im->v, cw, ch, im->uv_stride)) return -1;
	const size_t stride = (size_t)w * 3;
	uint8_t* rgb = malloc(2 * stride);
	if (!rgb) return -1;
	int rc = 0;
	for (uint32_t y = 0; y < h && !rc;) {
		const int pair = y && y + 1 < h;
		const size_t a = (size_t)(y / 2) * im->uv_stride;
		const size_t b = pair ? a + im->uv_stride : a;
		const uint8_t* src = im->y + (size_t)y * im->y_stride;
		vp8_upsample_rgb_line_pair(src, pair ? src + im->y_stride : NULL, im->u + a, im->v + a,
		                           im->u + b, im->v + b, rgb, pair ? rgb + stride : NULL, w);
		rc = os_write_all(OS_STDOUT, rgb, pair ? 2 * stride : stride);
		y += pair ? 2 : 1;
	}
	free(rgb);
	return rc;
}

int main(int argc, char** argv) {
	EncPngImage img;
	EncYuv420Image yuv;
	if ((argc == 2 || argc == 3) && enc_png_read_file(argv[1], &img) == 0) {
		int rc = enc_yuv420_from_rgb_libwebp(img.data, img.width, img.height, img.width * img.channels,
		                                     img.channels, &yuv);
		if (!rc) {
			if (argc == 3) {
				if (!strcmp(argv[2], "sharp")) rc = enc_yuv420_sharpen_chroma(&yuv);
				else if (!strcmp(argv[2], "1") || !strcmp(argv[2], "2"))
					rc = enc_refine_chroma(&yuv, img.data, img.channels, argv[2][0] - '0', 0);
				else rc = -1;
			}
			if (!rc) rc = write_conversion(&yuv);
			enc_yuv420_free(&yuv);
		}
		enc_png_free(&img);
		if (!rc) return 0;
	}
	static const char msg[] = "enc_conversion: expected a readable PNG and writable stdout\n";
	os_write_all(OS_STDERR, msg, sizeof(msg) - 1);
	return 1;
}
