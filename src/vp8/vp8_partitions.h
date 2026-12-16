#pragma once

enum { VP8_MAX_TOKEN_PARTITIONS = 8 };

static inline int vp8_token_partition_count_valid(unsigned count) {
	return count == 1 || count == 2 || count == 4 || count == VP8_MAX_TOKEN_PARTITIONS;
}

static inline unsigned vp8_token_partition_for_row(unsigned row, unsigned count) {
	return row & (count - 1u);
}
