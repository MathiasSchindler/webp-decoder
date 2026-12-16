# Encoder plan / status (PNG → lossy WebP VP8)

Started 2026-01-08. This is the implementation status and milestone record for
the [lossy WebP encoder](README.md#encode-png). The completed milestones below
retain their original acceptance criteria; [features.md](features.md) covers
outstanding work and [encoder.md](encoder.md) covers quality tuning.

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
  key frame and one token partition. Segmentation is opt-in in `bpred-rdo`.
- Implemented modes: `dc`, `i16`, `bpred`, and the default `bpred-rdo`.
  Adaptive coefficient probabilities are enabled by default in the
  B_PRED modes. Loopfilter signaling defaults to on for `bpred-rdo` and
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
- `./build/encoder --loopfilter <in.png> <out.webp>` explicitly enables
  deblocking with header parameters derived from qindex. Use
  `--no-loopfilter` to opt out of the `bpred-rdo` default.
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

## Milestone status

| # | Milestone | Status | Primary module |
|---:|---|---|---|
| 0 | PNG reader (minimal subset) | Done | `src/encoder/enc_png.c` |
| 1 | WebP container writer | Done | `src/encoder/enc_riff.c` |
| 2 | VP8 bit/bool writer primitives | Done | `src/encoder/enc_bool.c` |
| 3 | Minimal VP8 key frame (solid 16×16) | Done | `src/encoder/enc_vp8_miniframe.c` |
| 4 | Arbitrary dimensions + padding/cropping | Done | `src/encoder/enc_pad.c` |
| 5 | RGB→YUV420 (deterministic) | Done | `src/encoder/enc_rgb_to_yuv.c` |
| 6 | Intra predict (DC only) + forward transform | Done | `src/encoder/enc_intra_dc.c`, `src/encoder/enc_transform.c` |
| 7 | Quantization + `-q` mapping | Done | `src/encoder/enc_quant.c` |
| 8 | Token encoding (non-zero coeffs) | Done | `src/encoder/enc_vp8_tokens.c` |
| 9 | Mode decisions + in-loop recon | Done (I16, B_PRED and B_PRED RDO) | `src/encoder/enc_recon.c` |
| 10 | Loopfilter params (header) | Done (enabled by default in `bpred-rdo`) | `src/encoder/enc_loopfilter.c` |
| 11 | Segmentation | Done (opt-in two-segment RDO) | `src/encoder/enc_segmentation.c`, `src/encoder/enc_vp8_tokens.c` |
| 12 | Token partitions > 1 | Not started | `src/encoder/enc_vp8_tokens.c` |
| 13 | `VP8X` + metadata chunks | Not started | `src/encoder/enc_riff.c` |
| 14 | Alpha (`ALPH`) | Not started | (new module) |
| 15 | Lossless (`VP8L`) | Not started | (new module) |
| 16 | Hardening/fuzzing | Not started | cross-cutting |

## Test data layout (repo contract)

- Use [prepared Commons PNGs](images/README.md) for routine correctness and
  quality measurements.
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

## Milestones (incremental and test-gated)

### M0 — Scaffolding + PNG reader (`src/encoder/enc_png.c`)

Goal: reliably load PNG input into RGB(A) buffers.

Implement:

- Minimal PNG decoder for inputs (likely reuse existing PNG logic patterns, but this time *reading* PNG)
  - Keep it tiny: support only what we need at first
  - Recommended initial subset: PNG 8-bit RGB/RGBA, no interlace, no palette

Tests:

- For each `images/synthetic/tiny/png-in/*.png`, decode to RGB and hash bytes
- Gate via `scripts/enc_m00_png_check.sh` (compares against `scripts/enc_m00_png_expected.txt`)
- Optional: cross-check with a known-good decoder (e.g. `python3 -c` via Pillow if available, or `ffmpeg`)

Deliverable artifact:

- Deterministic manifest for PNG inputs: `scripts/enc_m00_png_expected.txt`

Notes (current behavior):

- Supports common real-world dynamic-Huffman PNGs (zlib/DEFLATE) and propagates meaningful `errno` values on failure.

### M1 — WebP container writer (RFC 9649) (`src/encoder/enc_riff.c`)

Goal: write a correct RIFF/WebP container with a placeholder `VP8 ` chunk.

Implement:

- RIFF header + size fields
- `WEBP` signature
- One `VP8 ` chunk with payload bytes
- Correct padding to even sizes

Tests:

- `scripts/enc_m01_webp_container_smoke.sh` (wraps existing `images/synthetic/tiny/webp/*.webp` VP8 payloads and validates with `webpinfo`)
- Size fields match actual file length

### M2 — VP8 bit writer + boolean entropy encoder (`src/encoder/enc_bool.c`)

Goal: implement the VP8 bit writer + boolean entropy *encoder*.

Implement:

- A bounded bit writer
- VP8 bool encoder per RFC 6386 (inverse of the decoder’s bool decoder)

Tests:

- `scripts/enc_m02_bool_selftest.sh` (round-trip bool encoder → existing bool decoder)
- Deterministic synthetic sequence (fixed RNG seed inside `build/enc_boolselftest`)

### M3 — Minimal VP8 bitstream that decodes (solid-color 16×16)

Goal: produce a valid VP8 key frame that decodes to a constant image.

Status: **Done**.

Implementation notes (current narrow subset):

- Emits a single-macroblock (16×16) keyframe with `DC_PRED` for Y and UV.
- Token partition is “all EOB” (no residual coefficients).
- Coefficient probability update flags are all zero (defaults).

Tests:

- `scripts/enc_m03_miniframe_check.sh` (generates a WebP, decodes via our decoder, re-parses output PNG via our PNG reader, checks a pinned RGB hash)

Strategy:

- Start with a **single macroblock** (16×16) and then generalize.
- Use the simplest prediction choices and zero AC coefficients.

Primary modules: `src/encoder/enc_vp8_miniframe.c`, `src/encoder/enc_vp8_tokens.c`

Implement (VP8 essentials only):

- VP8 frame tag (key frame)
- Key-frame start code
- Width/height
- Minimal header fields (no segmentation, no prob updates)
- Token encoding for “all blocks EOB” (DC only, AC all zero)

Tests:

- `dwebp -ppm out.webp` succeeds
- Decode with our decoder and compare to libwebp `dwebp` output bytes
- For a synthetic solid input PNG (single RGB color), require exact pixel match after round-trip (because the reconstructed frame should be exactly constant)

Deliverable artifact:

- A tiny known-good WebP produced by our encoder whose decoded pixels are exactly known

### M4 — Generalize to arbitrary dimensions (still simple modes)

Primary module: `src/encoder/enc_pad.c`

Goal: handle arbitrary width/height with macroblock padding/cropping rules.

Status: **Done**.

Implement:

- Macroblock grid sizing (ceil/16)
- Write visible width/height (decoder crops)
- Emit per-macroblock prediction records and “all EOB” token data for the whole padded grid

Tests:

- `scripts/enc_m04_miniframe_check.sh` (generates a few sizes, decodes via our decoder, hashes RGB bytes)
- Manual spot check: `make enc_m04_miniframe && ./build/enc_m04_miniframe 31 9 out.webp && ./build/decoder -png out.webp out.png`

### M5 — RGB → YUV420 conversion (spec-consistent)

Primary module: `src/encoder/enc_rgb_to_yuv.c`

Goal: convert input RGB to YUV420 with stable, defined rounding.

Status: **Done**.

Implement:

- Mirror libwebp’s scalar conversion:
  - BT.601-style *limited-range* Y (offset 16) and U/V (offset 128)
  - Gamma-compressed chroma averaging (`kGamma=0.80`) during 4:2:0 subsampling
  - Edge replication for odd sizes (matches libwebp’s last row/column behavior)
- Alpha is ignored for now (RGBA treated as RGB)

Tests:

- `scripts/enc_m05_yuv_check.sh` (hash-gates I420 bytes for `images/synthetic/tiny/png-in/*.png`)
- Manual spot check:
  - `make enc_m05_yuvdump && ./build/enc_m05_yuvdump --i420 images/synthetic/tiny/png-in/solid_rgb_16x16_255_000_000.png out.i420`

### M6 — Intra prediction (DC only) + forward transforms

Primary modules: `src/encoder/enc_intra_dc.c`, `src/encoder/enc_transform.c`

Goal: for each block, compute residual = (input - predictor) and run the forward transforms.

Implement:

- Intra predictors: start with DC_PRED only
- Forward transforms (DCT/WHT)

This milestone does **not** include quantization or token encoding yet; it exists to lock down the
predictor/transform math deterministically (mirroring libwebp scalar behavior) before we start
throwing coeffs away.

Tests:

- `scripts/enc_m06_intra_check.sh` (hash-gates deterministic coefficient dumps for `images/synthetic/tiny/png-in/*.png`)
- Manual spot check:
  - `make enc_m06_intradump && ./build/enc_m06_intradump images/synthetic/tiny/png-in/solid_rgb_16x16_255_000_000.png out.bin`

### M7 — Quantization + `-q` mapping

Primary module: `src/encoder/enc_quant.c`

Goal: introduce quantization without mixing in mode decisions.

Implement:

- A simple, explicit mapping from `-q` to VP8 quant indices
- Start with a single global quant (no segmentation, no deltas)

This milestone also locks down the quality→qindex mapping and scalar quantization math
deterministically, via a manifest of quantized coefficient dumps (no token encoding yet).

Tests:

- `scripts/enc_m07_quant_check.sh` (hash-gates quantized coefficient dumps for `images/synthetic/tiny/png-in/*.png` across a small set of q values)
- Manual spot check:
  - `make enc_m07_quantdump && ./build/enc_m07_quantdump --q 75 images/synthetic/tiny/png-in/solid_rgb_16x16_255_000_000.png out.bin`

### M8 — Token encoding for non-zero coeffs

Primary module: `src/encoder/enc_vp8_tokens.c`

Goal: support real images (not just “all EOB”).

Implement:

- Tokenization and entropy coding for coefficient blocks
- Still keep `Total partitions: 1`

This milestone is validated by round-tripping our encoded token partition through the
existing decoder token parser and requiring the decoded coefficient hash to match the
coefficients we encoded.

Tests:

- Round-trip: encode → decode works across a curated subset of `images/synthetic/tiny/png-in/`

Deterministic gate:

- `scripts/enc_m08_tokens_check.sh` (hash-gates VP8 payload bytes for `images/synthetic/tiny/png-in/*.png` across a small set of q values; tool verifies coeff round-trip)
- Manual spot check:
  - `make enc_m08_tokentest && ./build/enc_m08_tokentest --q 75 images/synthetic/tiny/png-in/solid_rgb_16x16_255_000_000.png out.vp8`

### M9 — Mode decisions (still simple, deterministic)

Primary module: `src/encoder/enc_recon.c`

Goal: improve quality without exploding complexity.

Implemented (current slice):

- Per-macroblock **I16** luma mode decision among `DC_PRED`, `V_PRED`, `H_PRED`, `TM_PRED` using SAD on predictors built from **reconstructed neighbors**.
- Per-macroblock **UV (8x8)** mode decision among `DC_PRED`, `V_PRED`, `H_PRED`, `TM_PRED` using SAD on predictors built from **reconstructed neighbors**.
- Signal chosen `ymode` per macroblock in partition 0 (keyframe ymode tree/probs).
- Signal chosen `uv_mode` per macroblock in partition 0 (keyframe uv tree/probs).
- Add `B_PRED` (4x4 luma intra) with per-subblock mode decisions by SAD, signaled in partition 0 (keyframe bmode tree/probs).
- `bpred-rdo` scores reconstructed distortion and token rate. It supports
  `proxy`, `entropy`, and `dry-run` rate estimates and defaults to `dry-run`.

Tests:

- Deterministic encode→decode gate over `images/synthetic/tiny/png-in/*.png` and a small quality set.
  - RGB hash + mode-map hash: `scripts/enc_m09_modeenc_check.sh`
	- RGB hash + mode-map hash (includes b_modes): `scripts/enc_m09_bpredenc_check.sh`
- (Future) PSNR/SSIM improves or at least does not regress compared to “always DC_PRED” baseline

### M10 — Loop filter parameter selection

Primary module: `src/encoder/enc_loopfilter.c`

Goal: set loop filter header fields sensibly.

Implemented (current slice):

- Explicit `--loopfilter` and `--no-loopfilter` switches override the mode's
  default for deterministic loopfilter header params.
- The default is on for `bpred-rdo` and off for other modes.

Tests:

- `scripts/enc_m10_loopfilter_check.sh` gates `webpinfo -bitstream_info`-extracted header fields across a small quality set.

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

### M12 — Token partitions > 1

Goal: support multiple token partitions for performance / spec completeness.

Implement:

- Partition splitting and proper size table writing

Tests:

- Ensure `webpinfo` reports `Total partitions` > 1
- Decode success and stable output

### M13 — Container extensions and alpha (future)

- `VP8X` parsing and writing
- `ALPH` encoding for RGBA inputs (decide compression strategy)

### M16 — Robustness and hardening

Goal: make the encoder safe and deterministic.

- Validate all input sizes and avoid integer overflow
- Add fuzz-ish tests for PNG loader
- Ensure encoder never writes malformed containers on invalid input

---

## Current regression suite

[`make test`](scripts/README.md#routine-tests-commons-photos) checks prepared
Commons PNG inputs through the encoder and both decoders. Use `make test-deep`
for the synthetic milestone baselines, the [quality guardrail](quality.md)
to check heuristic changes, and [features.md](features.md) for new format work.
