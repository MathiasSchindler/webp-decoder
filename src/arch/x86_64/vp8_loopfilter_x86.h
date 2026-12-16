#pragma once

#include <stdint.h>

#if defined(__SSE2__) && (defined(__x86_64__) || defined(_M_X64)) && !defined(VP8_DISABLE_X86_SIMD)
#define ARCH_VP8_LOOPFILTER 1

// SSE2 loopfilter coverage: luma horizontal/simple edges, vertical normal/simple
// edges in 8-row chunks, and 8-wide chroma horizontal normal edges.
void arch_vp8_filter_h_edge_simple(uint8_t* src_q0, int stride, int filter_limit);
void arch_vp8_filter_v_edge_simple(uint8_t* src_q0, int stride, int filter_limit);
void arch_vp8_filter_mb_h_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold);
void arch_vp8_filter_subblock_h_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold);
void arch_vp8_filter_mb_h_edge8(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold);
void arch_vp8_filter_subblock_h_edge8(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold);
void arch_vp8_filter_mb_v_edge(uint8_t* src_q0, int stride, int edge_limit, int interior_limit, int hev_threshold,
                               int rows);
void arch_vp8_filter_subblock_v_edge(uint8_t* src_q0,
                                     int stride,
                                     int edge_limit,
                                     int interior_limit,
                                     int hev_threshold,
                                     int rows);
void arch_vp8_filter_subblock_v_luma(uint8_t* src, int stride, int edge_limit, int interior_limit, int hev_threshold);
#endif
