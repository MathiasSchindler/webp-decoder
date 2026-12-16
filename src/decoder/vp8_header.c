#include "vp8_header.h"

#include <errno.h>

static uint32_t load_u24_le(const uint8_t* p) {
	return ((uint32_t)p[0]) | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

static uint16_t load_u16_le(const uint8_t* p) {
	return (uint16_t)(((uint16_t)p[0]) | ((uint16_t)p[1] << 8));
}

int vp8_parse_keyframe_header(ByteSpan vp8_payload, Vp8KeyFrameHeader* out) {
	if (!out) return -1;
	*out = (Vp8KeyFrameHeader){0};

	// Frame tag (3 bytes) + start code (3 bytes) + w/h (2+2 bytes) = 10 bytes.
	if (!vp8_payload.data || vp8_payload.size < 10) {
		errno = EINVAL;
		return -1;
	}

	uint32_t tag = load_u24_le(vp8_payload.data);
	int key_frame_bit = (int)(tag & 1u); // 0 => key frame
	out->is_key_frame = key_frame_bit ? 0 : 1;
	out->profile = (uint8_t)((tag >> 1) & 7u);
	out->show_frame = (int)((tag >> 4) & 1u);
	out->first_partition_len = (tag >> 5) & 0x7FFFFu;

	// Key frame header only defined for key frames.
	if (!out->is_key_frame) {
		errno = EINVAL;
		return -1;
	}

	const uint8_t* p = vp8_payload.data + 3;
	out->start_code_ok = (p[0] == 0x9d && p[1] == 0x01 && p[2] == 0x2a) ? 1 : 0;
	if (!out->start_code_ok) {
		errno = EINVAL;
		return -1;
	}
	p += 3;

	uint16_t w = load_u16_le(p);
	uint16_t h = load_u16_le(p + 2);
	out->width = (uint16_t)(w & 0x3FFFu);
	out->x_scale = (uint8_t)((w >> 14) & 0x3u);
	out->height = (uint16_t)(h & 0x3FFFu);
	out->y_scale = (uint8_t)((h >> 14) & 0x3u);

	// Basic sanity.
	if (out->width == 0 || out->height == 0) {
		errno = EINVAL;
		return -1;
	}

	// Partition length must fit in remaining payload.
	// (We don't parse partitions yet, but we can bound-check to catch obvious corruption.)
	size_t header_bytes = 10;
	if ((size_t)out->first_partition_len > (vp8_payload.size - header_bytes)) {
		errno = EINVAL;
		return -1;
	}

	return 0;
}

int vp8_split_token_partitions(ByteSpan payload, uint32_t first_partition_len, unsigned count,
                               ByteSpan parts[VP8_MAX_TOKEN_PARTITIONS]) {
	if (!parts || !payload.data || !vp8_token_partition_count_valid(count) ||
	    payload.size < 10u || first_partition_len > payload.size - 10u) {
		errno = EINVAL;
		return -1;
	}
	const size_t table_off = 10u + (size_t)first_partition_len;
	const size_t table_size = 3u * (count - 1u);
	if (table_size > payload.size - table_off) {
		errno = EINVAL;
		return -1;
	}

	const uint8_t* sizes = payload.data + table_off;
	size_t off = table_off + table_size;
	for (unsigned i = 0; i + 1u < count; i++) {
		const size_t size = load_u24_le(sizes + 3u * i);
		if (size > payload.size - off) {
			errno = EINVAL;
			return -1;
		}
		parts[i] = (ByteSpan){payload.data + off, size};
		off += size;
	}
	parts[count - 1u] = (ByteSpan){payload.data + off, payload.size - off};
	return 0;
}
