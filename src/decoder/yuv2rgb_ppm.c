#include "yuv2rgb_ppm.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "../common/os.h"
#ifdef WEBP_HAVE_WORKER
#include "../platform/worker.h"
#endif
#include "../vp8/vp8_yuv_rgb.h"

static void upsample_rgb_line_pair(const uint8_t* top_y, const uint8_t* bottom_y, const uint8_t* top_u,
							   const uint8_t* top_v, const uint8_t* cur_u, const uint8_t* cur_v,
							   uint8_t* top_dst, uint8_t* bottom_dst, uint32_t len) {
	vp8_upsample_rgb_line_pair(top_y, bottom_y, top_u, top_v, cur_u, cur_v, top_dst, bottom_dst, len);
}

typedef struct {
	OsFile fd;
	uint32_t width;
	uint32_t height;
	uint32_t row_bytes;
	uint32_t batch_rows;
	uint32_t next_y;
	uint32_t pending;
	uint8_t* rows;
	Yuv420PpmProfile* profile;
} PpmWriter;

static char* append_decimal(char* dst, uint32_t value) {
	char digits[10];
	unsigned n = 0;
	do {
		digits[n++] = (char)('0' + value % 10u);
		value /= 10u;
	} while (value);
	while (n) *dst++ = digits[--n];
	return dst;
}

static int ppm_writer_begin(PpmWriter* w, OsFile fd, uint32_t width, uint32_t height, Yuv420PpmProfile* profile) {
	if (fd == OS_INVALID_FILE || width == 0 || height == 0) {
		errno = EINVAL;
		return -1;
	}
	if (width > UINT32_MAX / 3u) {
		errno = EFBIG;
		return -1;
	}
	*w = (PpmWriter){
		.fd = fd, .width = width, .height = height, .row_bytes = width * 3u,
		.batch_rows = height < 16u ? ((height + 1u) & ~1u) : 16u, .profile = profile,
	};
	w->rows = (uint8_t*)malloc((size_t)w->row_bytes * w->batch_rows);
	if (!w->rows) {
		errno = ENOMEM;
		return -1;
	}

	char header[32] = "P6\n";
	char* end = append_decimal(header + 3, width);
	*end++ = ' ';
	end = append_decimal(end, height);
	memcpy(end, "\n255\n", 5);
	const uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
	if (os_write_all(fd, header, (size_t)(end + 5 - header)) != 0) return -1;
	if (profile) profile->header_write_ns += os_monotonic_raw_ns() - t0;
	return 0;
}

static int ppm_emit_pair(PpmWriter* w, const uint8_t* top_y, const uint8_t* bottom_y, const uint8_t* top_u,
                         const uint8_t* top_v, const uint8_t* cur_u, const uint8_t* cur_v) {
	Yuv420PpmProfile* profile = w->profile;
	uint8_t* top_row = w->rows + (size_t)w->pending * w->row_bytes;
	uint64_t t0 = profile ? os_monotonic_raw_ns() : 0;
	upsample_rgb_line_pair(top_y, bottom_y, top_u, top_v, cur_u, cur_v, top_row, top_row + w->row_bytes, w->width);
	if (profile) profile->yuv_to_rgb_ns += os_monotonic_raw_ns() - t0;
	w->pending += bottom_y ? 2u : 1u;
	w->next_y += 2u;
	if (w->pending == w->batch_rows || w->next_y >= w->height) {
		t0 = profile ? os_monotonic_raw_ns() : 0;
		if (os_write_all(w->fd, w->rows, (size_t)w->pending * w->row_bytes) != 0) return -1;
		if (profile) profile->pixel_write_ns += os_monotonic_raw_ns() - t0;
		w->pending = 0;
	}
	return 0;
}

static int ppm_write_window(void* user, const Yuv420Image* img, uint32_t origin_y, uint32_t ready_y) {
	PpmWriter* w = (PpmWriter*)user;
	Yuv420PpmProfile* profile = w->profile;
	if (ready_y > w->height || ready_y < origin_y || ready_y - origin_y > img->height || w->next_y < origin_y) {
		errno = EINVAL;
		return -1;
	}
	const uint32_t ch = (w->height + 1u) >> 1;
	const uint32_t origin_cy = origin_y >> 1;
	uint64_t t0;

	// Row 0 is special-cased: mirror the chroma samples at boundary.
	if (w->next_y == 0 && ready_y != 0) {
		const uint8_t* y0 = img->y;
		const uint8_t* u0 = img->u;
		const uint8_t* v0 = img->v;
		t0 = profile ? os_monotonic_raw_ns() : 0;
		upsample_rgb_line_pair(y0, NULL, u0, v0, u0, v0, w->rows, NULL, w->width);
		if (profile) profile->yuv_to_rgb_ns += os_monotonic_raw_ns() - t0;
		t0 = profile ? os_monotonic_raw_ns() : 0;
		if (os_write_all(w->fd, w->rows, w->row_bytes) != 0) return -1;
		if (profile) profile->pixel_write_ns += os_monotonic_raw_ns() - t0;
		w->next_y = 1;
	}

	// Process pairs of rows (1,2), (3,4), ... like libwebp's fancy upsampler.
	while (w->next_y < ready_y && (w->next_y + 1u < ready_y || ready_y == w->height)) {
		const uint32_t y = w->next_y;
		const uint8_t* top_y = img->y + (size_t)(y - origin_y) * img->stride_y;
		const uint8_t* bottom_y = (y + 1u < w->height) ? top_y + img->stride_y : NULL;

		const uint32_t top_cy = y >> 1;
		const uint32_t cur_cy = (top_cy + 1u < ch) ? (top_cy + 1u) : (ch - 1u);
		const uint8_t* top_u = img->u + (size_t)(top_cy - origin_cy) * img->stride_uv;
		const uint8_t* top_v = img->v + (size_t)(top_cy - origin_cy) * img->stride_uv;
		const uint8_t* cur_u = img->u + (size_t)(cur_cy - origin_cy) * img->stride_uv;
		const uint8_t* cur_v = img->v + (size_t)(cur_cy - origin_cy) * img->stride_uv;

		if (ppm_emit_pair(w, top_y, bottom_y, top_u, top_v, cur_u, cur_v) != 0) return -1;
	}

	return 0;
}

int yuv420_write_ppm_fd(OsFile fd, const Yuv420Image* img) {
	return yuv420_write_ppm_fd_profiled(fd, img, NULL);
}

int yuv420_write_ppm_fd_profiled(OsFile fd, const Yuv420Image* img, Yuv420PpmProfile* profile) {
	const uint64_t start = profile ? os_monotonic_raw_ns() : 0;
	if (profile) memset(profile, 0, sizeof(*profile));
	if (!img || !img->y || !img->u || !img->v) {
		errno = EINVAL;
		return -1;
	}
	PpmWriter w = {0};
	int rc = ppm_writer_begin(&w, fd, img->width, img->height, profile);
	if (rc == 0) rc = ppm_write_window(&w, img, 0, img->height);
	free(w.rows);
	if (profile && rc == 0) profile->total_ns = os_monotonic_raw_ns() - start;
	return rc;
}

int vp8_write_ppm_stream_fd(OsFile fd, ByteSpan vp8_payload) {
	Vp8KeyFrameHeader kf;
	if (vp8_parse_keyframe_header(vp8_payload, &kf) != 0 || !kf.is_key_frame) {
		errno = EINVAL;
		return -1;
	}
	PpmWriter w = {0};
	int rc = ppm_writer_begin(&w, fd, kf.width, kf.height, NULL);
	if (rc == 0) rc = vp8_decode_keyframe_filtered_rows(vp8_payload, &kf, ppm_write_window, &w);
	free(w.rows);
	return rc;
}

#ifdef WEBP_HAVE_WORKER
enum { PPM_QUEUE_SLOTS = 4, PPM_STRIP_ROWS = 16 };

typedef struct {
	uint8_t* storage;
	uint32_t stride;
	uint32_t sent_y;
	OsWorkerChannel* channel;
} PpmQueue;

static size_t ppm_slot_bytes(uint32_t stride) {
	return (size_t)stride * PPM_STRIP_ROWS * 3u / 2u;
}

static Yuv420Image ppm_queue_slot(const PpmQueue* q, uint32_t y) {
	const uint32_t slot = (y / PPM_STRIP_ROWS) % PPM_QUEUE_SLOTS;
	uint8_t* base = q->storage + ppm_slot_bytes(q->stride) * slot;
	const uint32_t uv_stride = q->stride / 2u;
	uint8_t* u = base + (size_t)q->stride * PPM_STRIP_ROWS;
	uint8_t* v = u + (size_t)uv_stride * (PPM_STRIP_ROWS / 2u);
	return (Yuv420Image){.width = q->stride, .height = PPM_STRIP_ROWS, .stride_y = q->stride, .stride_uv = uv_stride,
	                     .y = base, .u = u, .v = v};
}

static int ppm_publish_rows(void* user, const Yuv420Image* window, uint32_t origin_y, uint32_t ready_y) {
	PpmQueue* q = (PpmQueue*)user;
	for (; q->sent_y < ready_y; q->sent_y += PPM_STRIP_ROWS) {
		if (q->sent_y >= PPM_QUEUE_SLOTS * PPM_STRIP_ROWS && os_worker_wait(q->channel) != 0) return -1;
		const Yuv420Image slot = ppm_queue_slot(q, q->sent_y);
		const uint32_t rel_y = q->sent_y - origin_y;
		memcpy(slot.y, window->y + (size_t)rel_y * window->stride_y, (size_t)slot.stride_y * PPM_STRIP_ROWS);
		memcpy(slot.u, window->u + (size_t)(rel_y / 2u) * window->stride_uv, (size_t)slot.stride_uv * (PPM_STRIP_ROWS / 2u));
		memcpy(slot.v, window->v + (size_t)(rel_y / 2u) * window->stride_uv, (size_t)slot.stride_uv * (PPM_STRIP_ROWS / 2u));
		if (os_worker_notify(q->channel) != 0) return -1;
	}
	return 0;
}

static int ppm_consume_rows(PpmWriter* w, const PpmQueue* q) {
	for (uint32_t y = 0; y < w->height; y += PPM_STRIP_ROWS) {
		if (os_worker_wait(q->channel) != 0) return -1;
		const Yuv420Image slot = ppm_queue_slot(q, y);
		if (y != 0) {
			// Fancy upsampling crosses the strip boundary. Release the
			// preceding slot only after converting the pair that uses it.
			const Yuv420Image prev = ppm_queue_slot(q, y - PPM_STRIP_ROWS);
			const size_t luma_last = (size_t)prev.stride_y * (PPM_STRIP_ROWS - 1u);
			const size_t uv_last = (size_t)prev.stride_uv * (PPM_STRIP_ROWS / 2u - 1u);
			if (ppm_emit_pair(w, prev.y + luma_last, slot.y, prev.u + uv_last, prev.v + uv_last, slot.u, slot.v) != 0)
				return -1;
			if (os_worker_notify(q->channel) != 0) return -1;
		}
		const uint32_t end = y + PPM_STRIP_ROWS < w->height ? y + PPM_STRIP_ROWS : w->height;
		if (ppm_write_window(w, &slot, y, end) != 0) return -1;
	}
	return 0;
}

typedef struct {
	OsFile fd;
	ByteSpan payload;
	Vp8KeyFrameHeader keyframe;
	uint32_t stride;
} PpmWork;

static int ppm_produce(OsWorkerChannel* channel, void* shared, void* context) {
	const PpmWork* work = context;
	PpmQueue queue = {.storage = shared, .stride = work->stride, .channel = channel};
	return vp8_decode_keyframe_filtered_rows(work->payload, &work->keyframe, ppm_publish_rows, &queue);
}

static int ppm_consume(OsWorkerChannel* channel, void* shared, void* context) {
	const PpmWork* work = context;
	const PpmQueue queue = {.storage = shared, .stride = work->stride, .channel = channel};
	PpmWriter writer = {0};
	int rc = ppm_writer_begin(&writer, work->fd, work->keyframe.width, work->keyframe.height, NULL);
	if (rc == 0) rc = ppm_consume_rows(&writer, &queue);
	free(writer.rows);
	return rc;
}

int vp8_write_ppm_worker_fd(OsFile fd, ByteSpan vp8_payload) {
	PpmWork work = {.fd = fd, .payload = vp8_payload};
	if (vp8_parse_keyframe_header(vp8_payload, &work.keyframe) != 0 || !work.keyframe.is_key_frame) {
		errno = EINVAL;
		return -1;
	}
	work.stride = (work.keyframe.width + 15u) & ~15u;
	return os_worker_run(PPM_QUEUE_SLOTS * ppm_slot_bytes(work.stride), ppm_produce, ppm_consume, &work);
}
#endif
