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

The current research cycle is lossy VP8 still images. Start with M24 and
the slow M25 quality ceiling before promoting any M26–M28 heuristic.
Container extensions, alpha and VP8L remain future work; none of these
experiments adds a decoder or production runtime dependency.

| # | Milestone | Status | Primary module |
|---:|---|---|---|
| 11 | Safe default segmentation | Opt-in implemented; default selection open | `src/encoder/enc_segmentation.c`, `src/encoder/enc_vp8_tokens.c` |
| 13 | `VP8X` + metadata chunks | Not started | `src/encoder/enc_riff.c` |
| 14 | Alpha (`ALPH`) | Not started | (new module) |
| 15 | Lossless (`VP8L`) | Not started | (new module) |
| 16 | Hardening/fuzzing | Not started | cross-cutting |
| 21 | Reuse inverse-transform work in DC refinement | Byte-exact prototypes tested; no speedup | `src/encoder/enc_recon.c`, `src/vp8/` |
| 22 | Broader, cheaper coefficient trellis | Opt-in trials implemented; quality/speed gate open | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| 23 | Reduce candidate coefficient-rate cost | Profiled; not started | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| 24 | Reproducible lossy evaluation and telemetry | Byte-budget runner and source-disjoint split implemented | `scripts/benchmark_encoder.py`, `images/commons-evaluation-sources.json` |
| 25 | Perceptual search and target-size oracle | Grid search implemented; local refinement open | `scripts/benchmark_encoder.py`, `src/encoder/enc_recon.c` |
| 26 | Reconstruction-aware RGB-to-YUV420 | SharpYUV comparator implemented; local prototype open | `src/encoder/enc_rgb_to_yuv.c` |
| 27 | Perceptual bit allocation and bounded lookahead | Proposed | `src/encoder/enc_segmentation.c`, `src/encoder/enc_recon.c` |
| 28 | Train a cheap candidate shortlist offline | Proposed | `src/encoder/enc_recon.c`, `scripts/` |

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

Reusing the shared AC transform was byte-exact, but the best portable
prototype only tied Clang's auto-vectorized ARM64 IDCT in isolation.
Keep the existing kernel. Revisit with a vector-friendly layout or
avoid materializing unused samples during the boundary-error check.
Require byte-identical results and an analysis-time gain on native targets.

### M22 — Broader, cheaper coefficient trellis

The cheaper B_PRED search now deduplicates candidate levels and shares
cost work across contexts. Additional I16 luma and chroma trials are
independently opt-in. I16 did not improve rate-distortion; chroma's small
gains did not justify its CPU cost. Revisit candidate admission and use
held-out photos before considering a default.

### M23 — Reduce candidate coefficient-rate cost

The encoder profile shows that coefficient-rate estimation is a larger
target than final token writing in RDO. Measure table reuse or an exact
shortlist cost to avoid rescoring rejected candidates. Require identical
encoded output for exact shortcuts; evaluate approximations on matched
SSIM, RGB PSNR, and native encode time.

### M24 — Reproducible lossy evaluation and telemetry

- Start with the [byte-budget runner](quality.md#lossy-encoder-experiments-at-fixed-byte-budgets):
  verified RGB8 inputs, two-decoder pixel parity, actual RIFF file bytes,
  repeat timings, optional `--profile` data, and binary/input hashes.
  Record RGB PSNR plus native Butteraugli and SSIMULACRA2 where available.
- Keep scene IDs disjoint across tuning and evaluation, including all
  derivative sizes. The first six scenes cover fine texture, colored edges,
  artificial lighting, architecture, and dark noisy gradients. Expand with
  independently reviewed images if adding materially different content such
  as faces, flat graphics, text, or smooth skies. Freeze evaluation scenes
  before tuning; if results drive more tuning, get new confirmation scenes.
- Add per-scene matched-rate and matched-score curve summaries over common
  intervals only, with missing overlap and budget utilization reported.
  Preserve raw points and worst cases; do not aggregate resolutions as
  independent scenes. Compare native timings separately from emulated ones.
- Use the upstream metric CLIs as references for any future standalone
  metric implementation. Verify scores on identical images, controlled
  blur/ringing/chroma shifts, and real encodes before substituting a tool.

### M25 — Perceptual search and target-size oracle

- Establish the attainable quality with a slow encoder-side search: combine
  quality, segmentation, filter, mode-signal, and shortlist options; decode
  each candidate before scoring. The best-on-grid `ours-envelope` is a
  starting point, not the global optimum or a production speed claim.
- Densify the quality grid near the budget and refine only promising
  candidates. Do not assume file size or perceptual score is monotonic
  in quality. Compare the envelope to both the existing default and
  `cwebp -m 4` at the same actual byte limits and report search cost.
- Follow with a fast target-size controller only if the slow search shows
  consistent headroom. It must not exceed the requested budget; report an
  unattainable target explicitly. Check perceptual results against PSNR,
  Butteraugli, and crops on frozen held-out scenes.

### M26 — Reconstruction-aware RGB-to-YUV420

- Use `cwebp` with and without `-sharp_yuv` to estimate the benefit of a
  better chroma conversion independently of our mode search.
- Prototype an opt-in fixed-point converter that accounts for decoder
  chroma reconstruction. Start with flat colors and saturated edges;
  include texture and near-gray gradients to catch color shifts and halos.
- Keep the standard VP8 4:2:0 payload. Measure conversion and total
  time separately, compare at matched bytes, and reject a default that
  merely trades chroma artifacts for smoothing or luma loss.

### M27 — Perceptual bit allocation and bounded lookahead

- Test content-aware use of existing VP8 segments and coefficient
  decisions before increasing search width. Compare each change in
  isolation against the M11 and M22 options.
- Then try beam widths two and four on short runs of neighboring blocks.
  Propagate legal reconstructed edges and entropy state along each branch;
  score the final decoded image, including deblocking, and account for
  the bits used to signal modes, segments, and coefficients.
- Keep slow search opt-in until it shows a repeatable matched-rate
  perceptual gain on held-out scenes, without obvious localized damage.
  Consider a default only if pruning preserves most of the gain at a
  comparable native encode time.

### M28 — Train a cheap candidate shortlist offline

- Log sampled exhaustive RDO candidates, cheap features (quantizer, SATD,
  texture, neighbor modes), exact costs, selected modes, and evaluation
  counts. Measure shortlist recall and cost regret against exhaustive
  search by scene, quality and block type.
- Compare simple rules or a small integer decision tree against the
  existing SATD shortlist and `--rdo-reuse` before adopting a larger model.
  Run training offline; ship only freestanding C decisions. Leave
  exhaustive evaluation available for uncertain blocks.
- Require a measurable native analysis-time improvement (target at least
  10% over the best comparable shortlist), plus similar matched-rate
  quality, no severe scene regressions, and exact independent-decoder
  parity. Integrate with M23's candidate-cost measurements rather than
  optimizing tree recall in isolation.

---

## Current regression suite

[`make test`](scripts/README.md#routine-tests-commons-photos) checks prepared
Commons PNG inputs through the encoder and both decoders. Use `make test-deep`
for the synthetic milestone baselines, the [quality guardrail](quality.md)
to check heuristic changes, and [features.md](features.md) for new format work.
