#pragma once

#include <stdint.h>

static inline int vp8_lf_iabs_i32(int v) { return (v < 0) ? -v : v; }

static inline int vp8_lf_clamp_i8(int v) {
	if (v < -128) return -128;
	if (v > 127) return 127;
	return v;
}

static inline uint8_t vp8_lf_clamp_u8(int v) {
	if (v < 0) return 0;
	if (v > 255) return 255;
	return (uint8_t)v;
}

static inline int vp8_lf_p_at(const uint8_t* q0, int step, int k) {
	return (int)q0[k * step];
}

static inline int vp8_lf_high_edge_variance(const uint8_t* q0, int step, int hev_threshold) {
	int p1 = vp8_lf_p_at(q0, step, -2);
	int p0 = vp8_lf_p_at(q0, step, -1);
	int q0v = vp8_lf_p_at(q0, step, 0);
	int q1 = vp8_lf_p_at(q0, step, 1);
	return vp8_lf_iabs_i32(p1 - p0) > hev_threshold || vp8_lf_iabs_i32(q1 - q0v) > hev_threshold;
}

static inline int vp8_lf_simple_threshold(const uint8_t* q0, int step, int filter_limit) {
	int p1 = vp8_lf_p_at(q0, step, -2);
	int p0 = vp8_lf_p_at(q0, step, -1);
	int q0v = vp8_lf_p_at(q0, step, 0);
	int q1 = vp8_lf_p_at(q0, step, 1);
	return (vp8_lf_iabs_i32(p0 - q0v) * 2 + (vp8_lf_iabs_i32(p1 - q1) >> 1)) <= filter_limit;
}

static inline int vp8_lf_normal_threshold(const uint8_t* q0, int step, int edge_limit, int interior_limit) {
	int I = interior_limit;
	int E = edge_limit;
	if (!vp8_lf_simple_threshold(q0, step, 2 * E + I)) return 0;

	int p3 = vp8_lf_p_at(q0, step, -4);
	int p2 = vp8_lf_p_at(q0, step, -3);
	int p1 = vp8_lf_p_at(q0, step, -2);
	int p0 = vp8_lf_p_at(q0, step, -1);
	int q0v = vp8_lf_p_at(q0, step, 0);
	int q1 = vp8_lf_p_at(q0, step, 1);
	int q2 = vp8_lf_p_at(q0, step, 2);
	int q3 = vp8_lf_p_at(q0, step, 3);

	return vp8_lf_iabs_i32(p3 - p2) <= I && vp8_lf_iabs_i32(p2 - p1) <= I && vp8_lf_iabs_i32(p1 - p0) <= I && vp8_lf_iabs_i32(q3 - q2) <= I &&
	       vp8_lf_iabs_i32(q2 - q1) <= I && vp8_lf_iabs_i32(q1 - q0v) <= I;
}

static inline void vp8_lf_filter_common(uint8_t* q0, int step, int use_outer_taps) {
	int p1 = vp8_lf_p_at(q0, step, -2);
	int p0 = vp8_lf_p_at(q0, step, -1);
	int q0v = vp8_lf_p_at(q0, step, 0);
	int q1 = vp8_lf_p_at(q0, step, 1);

	int a = 3 * (q0v - p0);
	if (use_outer_taps) a += vp8_lf_clamp_i8(p1 - q1);
	a = vp8_lf_clamp_i8(a);

	int f1 = vp8_lf_clamp_i8(a + 4) >> 3;
	int f2 = vp8_lf_clamp_i8(a + 3) >> 3;

	q0[0] = vp8_lf_clamp_u8(q0v - f1);
	q0[-step] = vp8_lf_clamp_u8(p0 + f2);

	if (!use_outer_taps) {
		int a2 = (f1 + 1) >> 1;
		q0[step] = vp8_lf_clamp_u8(q1 - a2);
		q0[-2 * step] = vp8_lf_clamp_u8(p1 + a2);
	}
}

static inline void vp8_lf_filter_mb_edge(uint8_t* q0, int step) {
	int p2 = vp8_lf_p_at(q0, step, -3);
	int p1 = vp8_lf_p_at(q0, step, -2);
	int p0 = vp8_lf_p_at(q0, step, -1);
	int q0v = vp8_lf_p_at(q0, step, 0);
	int q1 = vp8_lf_p_at(q0, step, 1);
	int q2 = vp8_lf_p_at(q0, step, 2);
	int q3 = vp8_lf_p_at(q0, step, 3);

	(void)q3;
	int w = vp8_lf_clamp_i8(vp8_lf_clamp_i8(p1 - q1) + 3 * (q0v - p0));

	int a = (27 * w + 63) >> 7;
	q0[-step] = vp8_lf_clamp_u8(p0 + a);
	q0[0] = vp8_lf_clamp_u8(q0v - a);

	a = (18 * w + 63) >> 7;
	q0[-2 * step] = vp8_lf_clamp_u8(p1 + a);
	q0[step] = vp8_lf_clamp_u8(q1 - a);

	a = (9 * w + 63) >> 7;
	q0[-3 * step] = vp8_lf_clamp_u8(p2 + a);
	q0[2 * step] = vp8_lf_clamp_u8(q2 - a);
}

