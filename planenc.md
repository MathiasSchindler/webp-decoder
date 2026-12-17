# Encoder plan / status (PNG → lossy WebP VP8)

Started 2026-01-08. This is the implementation status and open roadmap for
the [lossy WebP encoder](README.md#encode-png). [features.md](features.md)
describes format extensions, and [encoder.md](encoder.md) records measured
quality and speed work.

Design philosophy (same as the decoder work):

- One eye on the specs: `rfc9649.txt` (WebP container) + `rfc6386.txt` (VP8)
- One eye on oracle behavior: libwebp tools (`cwebp`, `dwebp`, `webpinfo`)
- **Incremental steps** with **gated tests**; no “big bang” encoder.

Implementation constraint:

- **C11**, no external runtime libraries or standard C library. On Linux
  x86-64 the encoder uses system calls; on Windows ARM64 it uses Windows
  system DLLs. Test tools are separate.

Important note up front: a practical encoder will not be bit-identical to libwebp unless we intentionally clone libwebp’s heuristics. Our oracle strategy is therefore:

- **Validity/conformance**: output must parse (`webpinfo`) and decode (`dwebp`, our decoder).
- **Round-trip correctness**: decoded pixels must match expectation for synthetic test vectors (where the “correct” reconstruction is unambiguous).
- **Regression-stable quality metrics**: PSNR/SSIM on a small corpus for non-trivial images.
- **Field-level comparisons** where meaningful: header fields, loopfilter flags, segmentation flags, partition sizes, etc.

---

## Current scope

- Input: non-interlaced 8- or 16-bit grayscale or RGB PNG, with or without
  alpha. The decoder expands grayscale to RGB and takes the high byte of
  16-bit samples; the encoder ignores alpha.
- Output: simple lossy WebP (`RIFF`/`WEBP` + one `VP8 ` chunk), with one
  key frame and 1, 2, 4, or 8 token partitions. Segmentation is opt-in in `bpred-rdo`.
- Implemented modes: `dc`, `i16`, `bpred`, and the default `bpred-rdo`.
  Adaptive coefficient probabilities are enabled by default in the
  B_PRED modes. Loopfilter selection defaults to automatic for `bpred-rdo` and
  off for the other modes.

Not implemented:

- `VP8X` / metadata chunks (`ICCP`/`EXIF`/`XMP`)
- Alpha output (`ALPH`) and input compositing
- Animation
- Lossless (`VP8L`)
- Inter frames

---

## Testing philosophy and scripts

This project is intentionally “oracle-driven” and test-gated.

- Prefer **shell scripts** under `scripts/` (matching the decoder workflow).
- If we need small helpers, prefer **C** (tiny deterministic tools).
- **Python is allowed** for minor test glue when it materially reduces friction, but keep it minimal.
- We are free to add **test vectors at any time** under `images/` (e.g. tiny synthetic PNGs/WebPs) when a milestone needs a stable, focused input.

---

## Tooling contracts (encoder CLI)

Current CLI:

- `./build/encoder <in.png> <out.webp>` encodes lossy VP8 (defaults: `--q 75`, `--mode bpred-rdo`)
- `./build/encoder --q <0..100> --mode <bpred-rdo|bpred|i16|dc> <in.png> <out.webp>` selects quality and intra mode
- `--partitions 1|2|4|8` selects the number of VP8 token partitions.
  One is the default. `--parallel-tokens` opts into parallel writing for
  2, 4, or 8 partitions. `--parallel-tokens-auto` admits large 4/8-partition
  frames and caps the worker count at four.
- `--trellis`, `--trellis-i16`, and `--trellis-uv` are independent guarded
  AC trials for dry-run `bpred-rdo`. `--rdo-reuse` is an opt-in shortlist
  for the adaptive second RDO pass.
- `--profile` emits stage timings and sampled macroblock timings as CSV
  on stderr.
- `--bpred-rdo-signal entropy` estimates 4×4 mode signaling from the
  actual above and left VP8 modes. The default remains `proxy`.
- `--loopfilter-auto` selects a deblocking level from reconstructed edges
  and is the `bpred-rdo` default. `--loopfilter` forces the fixed qindex
  mapping, and `--no-loopfilter` disables deblocking.
- `./build/encoder --segmentation <in.png> <out.webp>` opts into
  variance-based macroblock quantization in `bpred-rdo`.

Use `--mode bpred` for the simple baseline.

Notes:

- The encoder is intended to be *valid* and deterministic; it is not expected to match libwebp (`cwebp`) heuristics.
- Run `./build/encoder` without arguments for the tuning options.

---

## Repo layout (encoder-only modules)

The [source map](src/README.md) is canonical. The CLI lives in
[`src/encoder_main.c`](src/encoder_main.c) and most encoder code in
[`src/encoder/`](src/encoder/). Common VP8 prediction, inverse transforms, and
quantizer primitives are shared with the decoder in [`src/vp8/`](src/vp8/).

---

## Open milestones

The current research cycle is lossy VP8 still images. Use the
[fixed-budget benchmark](quality.md#lossy-encoder-experiments-at-fixed-byte-budgets)
before promoting a heuristic. Container extensions, alpha and VP8L
remain future work; these experiments add no decoder or runtime dependency.

| # | Milestone | Status | Primary module |
|---:|---|---|---|
| 11 | Safe default segmentation | Opt-in implemented; default selection open | `src/encoder/enc_segmentation.c`, `src/encoder/enc_vp8_tokens.c` |
| 13 | `VP8X` + metadata chunks | Not started | `src/encoder/enc_riff.c` |
| 14 | Alpha (`ALPH`) | Not started | (new module) |
| 15 | Lossless (`VP8L`) | Not started | (new module) |
| 16 | Hardening/fuzzing | Not started | cross-cutting |
| 21 | Reuse inverse-transform work in DC refinement | Exact shortcuts implemented; Linux native timing open | `src/encoder/enc_recon.c`, `src/vp8/` |
| 28 | Train a cheap candidate shortlist offline | Trace, fit, and opt-in shortlist implemented; speed gate missed | `src/encoder/enc_recon.c`, `scripts/train_encoder_shortlist.py` |

Completed milestones remain covered by the [regression gates](scripts/README.md).
The Commons suite checks trellis, shortlist reuse, and serial/parallel
bytes for each supported parallel partition count. [encoder.md](encoder.md)
records the completed experiments and measurements.

## Test data layout (repo contract)

- Use [prepared Commons PNGs](images/README.md) for routine correctness and
  exploratory tuning. Use the separate Commons evaluation split to
  validate a frozen configuration without slowing routine tests.
- Use `images/synthetic/tiny/png-in/` and `images/synthetic/tiny/webp/`
  for the historical milestone gates when investigating a regression.
- Keep generated test outputs under `build/test-artifacts/`; the checked-in
  synthetic test manifests live in `scripts/`.

---

## Oracle tools

- `cwebp` (comparison encoder)
- `dwebp` (decode oracle)
- `webpinfo` (container/bitstream inspection)

Set `LIBWEBP_BIN_DIR` if they are not found by
[the test scripts](scripts/README.md).

Additionally, use our own decoder as a cross-check:

- `./build/decoder -png out.webp out.png` should succeed for encoded files

---

## Open milestone details

### M11 — Segmentation (optional but powerful)

Primary modules: `src/encoder/enc_segmentation.c`, `src/encoder/enc_recon.c`,
and `src/encoder/enc_vp8_tokens.c`.

Goal: support segmentation to allocate bits where needed.

Implemented:

- Split macroblocks into smoother and textured groups at the frame mean of
  their local luma activity (area-weighted variance of their visible 4×4
  blocks). The smoother group gets a finer quantizer and the textured
  group a coarser one, by up to four VP8 quantizer indices.
- Apply segment quantizer deltas in RDO and signal the same deltas and map in
  partition zero. Uniform maps and endpoints without room for symmetric
  deltas stay unsegmented. The loopfilter continues to use the frame level.

Tests:

- The Commons oracle suite checks both segment IDs and quantizer deltas via
  `-dump_mb`, deterministic encoded bytes, and exact pixels against `dwebp`
  and the streaming decoder. See [encoder.md](encoder.md) for quality results.
- Keep segmentation opt-in until a selection policy avoids meaningful
  regressions across held-out images and metrics.

### M13 — Container extensions and alpha (future)

- `VP8X` parsing and writing
- `ALPH` encoding for RGBA inputs (decide compression strategy)

### M16 — Robustness and hardening

Goal: make the encoder safe and deterministic.

- Validate all input sizes and avoid integer overflow
- Add fuzz-ish tests for PNG loader
- Ensure encoder never writes malformed containers on invalid input

### M21 — Reuse inverse-transform work in DC refinement

The encoder now evaluates the base residual first, skips trials that
cannot cross the improvement threshold, and shares the base IDCT when
an exact integer shift suffices. The winner's residual also feeds B_PRED
reconstruction directly. Require a byte-exact native Linux measurement
before closing the remaining cross-platform performance check.

### M28 — Train a cheap candidate shortlist offline

- Current tooling traces exhaustive B_PRED SATD and cost, selects a gap
  offline on tuning scenes, and measures recall and regret on evaluation
  scenes. The fitted gap needed more evaluations than fixed-six and was
  slower than the existing shortlists. Keep it opt-in.
- Next, test adding cheap texture and neighbor features, or reuse the
  best feature computations already done by the exact search. Try a
  small integer decision tree before adopting a larger model. Keep
  exhaustive evaluation for uncertain blocks.
- Require a measurable native analysis-time improvement (target at least
  10% over the best comparable shortlist), plus similar matched-rate
  quality, no severe scene regressions, and exact independent-decoder
  parity. Compare against the exact coefficient-rate shortcut rather than
  optimizing tree recall in isolation.

---

## Current regression suite

[`make test`](scripts/README.md#routine-tests-commons-photos) checks prepared
Commons PNG inputs through the encoder and both decoders. Use `make test-deep`
for the synthetic milestone baselines, the [quality guardrail](quality.md)
to check heuristic changes, and [features.md](features.md) for new format work.
