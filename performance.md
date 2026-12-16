# Decoder performance

This is the developer guide for build variants, measurement, and past tuning.
See the [user README](README.md) for basic usage.

## Building and measuring

The Linux x86-64 decoder is built with `-O3 -march=native` by default.
`NATIVE=0` selects the baseline x86-64 ISA; `SPEED=0` selects the size-oriented
build. The encoder is always built with `-Os -march=x86-64`. Both binaries
use the syscall-only runtime. Benchmark helpers can use libc and libwebp
without introducing production dependencies.

Use a fresh build directory per compiler and flag set: Make does not track
compiler flag changes as prerequisites. For example:

```sh
make CC=gcc-16 BUILD_DIR=build/gcc16
make CC=gcc-16 BUILD_DIR=build/gcc16-portable NATIVE=0
```

- [`benchmark_decode_png_csv.sh`](scripts/benchmark_decode_png_csv.sh) compares
  WebP-to-PNG CLI times against `dwebp`. Set `DWEBP` to point to a reference
  binary. These PNGs need not have the same compression or byte size.
- [`benchmark_decoder_modes.py`](scripts/benchmark_decoder_modes.py) measures
  whole-corpus timings for all five decoder modes.
- [`profile_decode_stages.py`](scripts/profile_decode_stages.py) reports stage
  times and can build a system-libwebp comparison helper. Compare PPM to PPM:
  the libwebp YUV API benchmark writes to memory rather than a file sink.
- [`profile_micro.py`](scripts/profile_micro.py) collects detailed counts
  and instrumented timings. The diagnostic paths buffer coefficients, while
  the production CLI streams them into reconstruction. Use uninstrumented
  CLI timings to accept or reject a speedup.

Example (the Commons photo set is optional local test data):

```sh
python3 scripts/profile_decode_stages.py \
  --webp-glob 'images/commons/generated-webp/*.webp' \
  --runs 5 --warmups 1 --out-dir build/profile/commons
```

For code changes, build baseline and candidate separately, warm both, and
alternate their order. Compare output bytes before interpreting timings. Pin
to one CPU if possible; record the CPU, compiler, corpus, and output sink.
Small-file tests include CLI startup; `/dev/null` timings exclude file
storage costs. `-info` includes coefficient statistics, not just headers.

## June 2026: native build and hotspot tuning

GCC 15.2, Ryzen 9 7900, native build, five runs over 433 local files
(35.987 MP), with regular-file output. Medians before and after the June
optimization pass:

| Mode | Baseline | Tuned |
| --- | ---: | ---: |
| `-info` | 0.512 s | 0.473 s |
| `-yuv` | 0.674 s | 0.513 s |
| `-yuvf` | 0.841 s | 0.658 s |
| `-ppm` | 1.028 s | 0.846 s |
| `-png` | 1.205 s | 1.007 s |

A subsequent stage profile on 28 large Commons WebPs (378.03 MP) measured
167.50 MP/s for our PPM path versus 215.64 MP/s for the system-libwebp
PPM helper. The largest instrumented times were entropy decoding (1.273 s)
and reconstruction (0.754 s). Hardware counters were unavailable on that host.

## December 2026: decode and output tuning

The decoder batches boolean reader refills, predicts directly into the
reconstruction planes, and retains padded strides through output. I420 uses
vectored writes to omit row padding without a frame copy. The pass also
reduces loopfilter threshold work, batches PPM rows, vectorizes PNG Adler-32
when SSSE3 is available, and speeds up hashing zero coefficients in `-info`.

GCC 15.2, Ryzen 9 7900, native build, five alternating warmed runs pinned to
one logical CPU. Output went to `/dev/null`; baseline was `676abe6`.

| Mode | Baseline | Tuned | Time saved |
| --- | ---: | ---: | ---: |
| `-info` | 2.471 s | 1.347 s | 45.5% |
| `-yuv` | 1.580 s | 1.265 s | 19.9% |
| `-yuvf` | 1.906 s | 1.569 s | 17.7% |
| `-ppm` | 2.136 s | 1.796 s | 15.9% |
| `-png` | 2.479 s | 2.022 s | 18.4% |

In separate matched PPM runs, the tuned CLI took 1.790 s versus 1.694 s
for the system libwebp 1.5.0 helper on the Commons photos. On 438 smaller
files (38.89 MP), it took 0.425 s versus 0.505 s. Native and `NATIVE=0`
builds matched the baseline in all five modes on both corpora and seven
generated boundary-size images; PPM matched libwebp as well.

## Follow-up: GCC 16 and instruction-set experiments

The test host's GCC 16 was Ubuntu's experimental 16.0.1 snapshot
(`r16-8246-g569ace1fa50`), not the system-default GCC 15.2. With the
same pre-change source, GCC 15 and GCC 16 were effectively tied on PPM
and PNG in the eight-photo sample. The GCC 16 ISA builds exposed an LTO
link issue: the compiler can introduce memory-operation calls after dropping
their in-tree implementations. The syscall runtime now explicitly keeps
these entry points available to LTO, with no external libc.

The follow-up uses one allocation for the four above-row coefficient
contexts and skips whole zero blocks when computing the diagnostic FNV-1a
coefficient hash. The PNG writer folds the IEEE CRC-32 polynomial with
PCLMULQDQ where available and uses two independent lanes with AVX2
VPCLMULQDQ. On other builds it retains the table path. SSE4.2 `CRC32` is
not interchangeable: it implements the CRC-32C polynomial, not PNG's
IEEE CRC-32.

GCC 16 native, Ryzen 9 7900, pinned and warmed as above, five alternating
runs against `9a74750`. All outputs were sent to `/dev/null`.

| Corpus | Mode | Before | After | Time saved |
| --- | --- | ---: | ---: | ---: |
| Large photos (28 files, 378.03 MP) | `-info` | 1.329 s | 1.156 s | 13.0% |
| Large photos | `-ppm` | 1.796 s | 1.797 s | Unchanged |
| Large photos | `-png` | 1.999 s | 1.904 s | 4.8% |
| Smaller files (438 files, 38.89 MP) | `-info` | 0.423 s | 0.401 s | 5.2% |
| Smaller files | `-ppm` | 0.427 s | 0.422 s | 1.2% |
| Smaller files | `-png` | 0.460 s | 0.444 s | 3.5% |

These are separate paired runs on the same eight-photo sample (four Commons
photos at qualities 20 and 80). Each cell shows the baseline for that pair
and the variant, in seconds:

| Variant | PPM | PNG |
| --- | ---: | ---: |
| Disable AVX-512, keep AVX2 (`-mno-avx512f`) | 0.564 → 0.589 | 0.604 → 0.630 |
| Prefer 512-bit vectors (`-mprefer-vector-width=512`) | 0.564 → 0.563 | 0.603 → 0.613 |
| Disable BMI2 (`-mno-bmi2`) | 0.564 → 0.562 | 0.602 → 0.602 |
| Disable LZCNT (`-mno-lzcnt`) | 0.565 → 0.574 | 0.602 → 0.613 |
| Disable carry-less multiply (`-mno-pclmul -mno-vpclmulqdq`) | — | 0.600 → 0.639 |
| Disable AVX2 with AVX-512 already off | 0.588 → 0.690 | 0.631 → 0.746 |
| Disable AVX with AVX2 and AVX-512 already off | 0.691 → 0.703 | 0.748 → 0.762 |
| Baseline x86-64 ISA (`NATIVE=0`) | 0.563 → 0.789 | 0.598 → 0.910 |

AVX2 made the largest difference among the individual vector settings tested.
Native AVX-512 code generation helped, but preferring the widest vectors did
not. LZCNT helped on this host; BMI2 made no clear difference. Switching to
single-lane PCLMULQDQ first reduced sample PNG time from 0.633 s to 0.621 s;
the separate two-lane comparison improved 0.618 s to 0.600 s.
These results do not justify making any of these extensions mandatory.

Skipping coefficient loops for marked macroblocks, a different zero-run
decoder, and a loopfilter parameter lookup table did not improve the sample
and were discarded. GCC 15 and GCC 16 native builds and the GCC 16 portable
build matched the prior decoder in all five modes on 473 inputs, including
seven generated edge sizes. PPM also matched libwebp. The portable and both
hardware CRC paths matched a bitwise reference for lengths 0–8192, including
unaligned buffers and incremental updates.
