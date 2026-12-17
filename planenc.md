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
  key frame and 1, 2, 4, or 8 token partitions. The default `bpred-rdo`
  can select chroma-aware segmentation automatically.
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
  actual above and left VP8 modes. [Automatic photo search][photo] uses
  entropy; `--rdo-legacy` restores two passes and proxy signaling.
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
| 11 | Safe default segmentation | [Automatic selection promoted; dark and small inputs excluded][photo] | `src/encoder/enc_segmentation.c`, `src/encoder/enc_vp8_tokens.c` |
| 13 | `VP8X` + metadata chunks | Not started | `src/encoder/enc_riff.c` |
| 14 | Alpha (`ALPH`) | Not started | (new module) |
| 15 | Lossless (`VP8L`) | Not started | (new module) |
| 16 | Hardening/fuzzing | Not started | cross-cutting |
| 21 | Reuse inverse-transform work in DC refinement | Exact shortcuts implemented; Linux native timing open | `src/encoder/enc_recon.c`, `src/vp8/` |
| 28 | Train a cheap candidate shortlist offline | Trace, fit, and opt-in shortlist implemented; speed gate missed | `src/encoder/enc_recon.c`, `scripts/train_encoder_shortlist.py` |
| R01 | Expand Commons coverage and reserve a fresh holdout | [45 originals; more categories needed][research] | `images/`, `scripts/prepare_commons_corpus.py` |
| R02 | Profile native encoder and libwebp costs | [ARM64 measured; Linux counters open][research] | `scripts/benchmark_encoder.py`, `src/encoder_main.c` |
| R03 | Compare VP8 bitstream decisions spatially | [Implemented and measured][research] | `src/decoder/`, `scripts/compare_encoder_maps.py` |
| R04 | Measure rate prediction errors and decision regret | [Count-only replay verified; policy audit added][followup] | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| R05 | Measure the value of adaptive re-analysis | [Two passes retained for fallback and legacy][photo] | `src/encoder/enc_recon.c` |
| R06 | Unify rate precision and coefficient contexts | [Fractional and entropy costs promoted for photos][photo] | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| R07 | Calibrate decision-specific lambda values | [I4/UV trials; trellis fit open][research] | `src/encoder/enc_recon.c`, `scripts/` |
| R08 | Try I16 first and terminate losing searches early | [Exact proxy and entropy bounds promoted][followup] | `src/encoder/enc_recon.c` |
| R09 | Reduce first-pass analysis work | [Single pass promoted for eligible photos][photo] | `src/encoder/enc_recon.c` |
| R10 | Evaluate perceptual texture distortion | [Haar trial opt-in][research] | `src/encoder/enc_recon.c` |
| R11 | Improve spatial bit allocation (M11) | [Tapered detail segmentation promoted; activity lambda opt-in][photo] | `src/encoder/enc_segmentation.c`, `src/encoder/enc_recon.c` |
| R12 | Batch and vectorize measured hot kernels | [ARM64 boundary SSE and reconstruction reuse promoted; x86 native open][followup] | `src/encoder/`, `src/arch/` |
| R13 | Learn when extra search pays off (M28) | [Offline rule tested; speed gate missed][research] | `scripts/train_encoder_shortlist.py`, `src/encoder/enc_recon.c` |

[research]: encoder.md#r01-r13-native-arm64-experiments
[followup]: encoder.md#count-only-search-and-entropy-signaling
[photo]: encoder.md#automatic-photo-search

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
- [Automatic photo search][photo] limits the segment delta at high quality.
  Recheck dark scenes, thumbnails and new non-photographic inputs before
  widening eligibility.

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

## Lossy VP8 research milestones

See the [first measurements][research] and [reproduction guide](quality.md#encoder-research-tools).
R01-R05 collect evidence to prioritize R06-R13. The R numbers are separate from the
M numbers above. Reuse existing experiments and reports rather than starting
new implementations of M11, M21 or M28.

### Completion and default promotion

Apply this checklist to **existing flags as well as new experiments**.
The goal is the best ordinary `encoder in.png out.webp` result, not a growing
list of switches users must discover.

1. Save a baseline of the current default. State the hypothesis, comparator,
   target improvement and tolerable regressions **before** evaluating. Isolate
   one change at a time; pin filtering, probability policy and other unrelated
   settings for ablations. Also compare the actual defaults end to end.
2. Run the [Commons regression suite](scripts/README.md#routine-tests-commons-photos).
   Require deterministic valid files and exact decoded pixel parity with
   `dwebp`. For exact optimizations and diagnostics, also require identical
   encoded bytes to the baseline, including quality endpoints and affected
   option combinations. Check native Linux x86-64 and Windows ARM64; mark
   missing runs explicitly. A cross-build is not a runtime test.
3. Follow the [benchmark guide](quality.md#lossy-encoder-experiments-at-fixed-byte-budgets).
   Use warm, interleaved native runs with timeouts; report paired medians and
   variability separately from instrumentation. Compare bytes at matched
   SSIMULACRA2, scores at matched bytes and time at matched quality. Cross-check
   Butteraugli and RGB PSNR. Report overlap, unreachable budgets, per-scene
   outliers and results by resolution and quality, not just averages. Do not
   extrapolate or equate numeric quality settings across encoders.
4. **Promote a proven win to the default in the same milestone** when the
   gain is repeatable beyond measurement noise on independent scenes and
   downsides in quality, size, latency and memory are negligible. If only a
   predictable subset benefits, test an automatic selector including its cost
   and fallback. Keep material tradeoffs opt-in; reject changes without a
   useful benefit. Recheck previously deferred options when the baseline changes.
5. Verify the unflagged CLI against the intended policy, test explicit overrides
   and rerun the combined default against the saved baseline. Update CLI help,
   [README.md](README.md), this plan and affected regression expectations
   for intentional changes. Record commands, revisions, tool versions, split,
   measurements and the decision in [encoder.md](encoder.md). Link the result
   from the status table, including negative results and remaining checks.

### R01 - Expand Commons coverage and reserve a fresh holdout

- Extend the existing manifests and preparation script toward 100 independent
  scenes. Cover feathers/fur, foliage, portraits, architecture, night scenes,
  gradients, illustrations, maps/text, saturated edges and noisy photos.
  Preserve attribution, source hashes and reproducible resizing.
- Keep routine tests small. Group related originals, crops and all 320/896/1920
  versions in one split. Separate training/tuning, validation and an untouched
  final test set. Treat previously consulted evaluation scenes as known data.
- Verify hashes, split disjointness and scene/category counts. Run a baseline
  sweep and publish coverage and missing points. Freeze settings before final
  evaluation; reserve new unseen scenes if test results feed further tuning.

### R02 - Profile native encoder and libwebp costs

- Benchmark default, `bpred` and native `cwebp -m 0/2/4/6` with method 4 as
  the main reference. Separate PNG-to-WebP CLI time, RGB-to-WebP and identical
  YUV420-to-VP8 inputs with test-only harnesses where supported. Document
  conversion, threading, compiler, CPU and SIMD settings.
- Pair uninstrumented timing with `--profile` and native sampling (see
  [performance.md](performance.md)). Collect cycles, instructions, branch and
  cache misses, peak memory and time per megapixel where available. Do not
  sum nested timers or interpret sampled totals as whole-frame times.
- Verify harness inputs and outputs against the corresponding production
  path. Report hotspots by quality, image class and platform, plus the
  maximum end-to-end gain implied by each stage's measured share.

### R03 - Compare VP8 bitstream decisions spatially

- Extend `-dump_mb` or reuse decoder diagnostics to export matched-size
  pairs from R02. Record segment IDs, effective quantizers, I16/B_PRED and
  chroma modes, skips, nonzero counts by frequency, filter settings,
  coefficient probabilities and partition sizes.
- Produce aligned maps of decisions and decoded RGB error against the source.
  Start with Elbrus Milky Way (our reported win) and Pastel Chalks (where
  simple `bpred` challenged RDO). Check multiple resolutions and pin filtering
  when isolating search effects. Measure RGB-YUV-RGB conversion loss separately.
- Check macroblock coverage, visible edge cropping, header fields and byte
  totals against `webpinfo` and file lengths. Report which differences merit
  controlled experiments; a spatial correlation alone is not a cause.

### R04 - Measure rate prediction errors and decision regret

- Extend sampled `--rdo-trace` output with estimated mode and coefficient
  costs, distortion, chosen candidate, runner-up and incoming contexts.
  Replay alternatives from the same probability and arithmetic-coder state
  using the real writer. Account for pending bits and normalization; do not
  subtract flushed byte counts for isolated blocks.
- Validate replay on the selected path against complete partition output.
  Report rate bias, error distribution, ranking reversals and regret (excess
  reference cost of the selected candidate over the best replayed candidate).
  Separate local estimates from effects on later blocks and final file size.
- Break down by pass, mode, qindex, position and activity. Identify whether
  rounding, missing neighbor contexts or signaling proxies dominate.

### R05 - Measure the value of adaptive re-analysis

- Compare both passes' modes, coefficients, reconstructed boundaries and
  probability tables. Count evaluated/pruned candidates, zero blocks and DC
  refinement attempts versus actual changes. Measure pass costs separately.
- Compare full RDO with first-pass decisions packed using final adaptive
  probabilities. Also test fixed probabilities separately so disabling
  adaptation is not confused with skipping re-analysis.
- Report changed-block fractions, bytes and perceptual gains per extra
  millisecond by scene and quality. Use these results to set R09's target.

### R06 - Unify rate precision and coefficient contexts

- Use R04 to test independently: retaining fractional bit costs through
  accumulation, carrying real above/left nonzero contexts across macroblocks,
  and context-aware signaling versus proxy. Reconcile subblock ranking with
  the final dry-run comparison. Rescale lambda to preserve units before R07.
- Keep candidate state private until commit. Check row boundaries, skips,
  Y2 presence, partition counts and score overflow at extreme settings.
  Compare estimated versus replayed ranks again, then measure actual files
  and runtime. Better estimates alone are not a promotion criterion.

### R07 - Calibrate decision-specific lambda values

- With stable R06 units, compare the existing qindex schedule to integer
  schedules based on effective quantization steps. Fit I4, I16, UV and
  trellis decisions separately; compare finished modes on a common scale.
- Tune on training scenes only. Check rounding, bounds, quality endpoints
  and segment deltas. Retain the simplest schedule that improves independent
  rate-distortion curves without substantial local regressions.

### R08 - Try I16 first and terminate losing searches early

- Establish the I16 incumbent first. Try likely 4x4 modes early using cheap
  neighbor or first-pass hints. Preserve original tie-breaking. Abandon
  B_PRED only with a lower bound valid for the **final** comparison; a
  partial sum of rounded estimates is not a bound on dry-run bits.
- Differentially test against exhaustive search, including ties, edges and
  adaptive contexts. Count subblocks and rate evaluations avoided and measure
  net time including ordering overhead. Evaluate heuristic cutoffs separately
  if exact pruning is insufficient.

### R09 - Reduce first-pass analysis work

- Based on R05, compare one full pass with adaptive packing, a cheap `bpred`
  statistics pass, reduced candidates and omitted DC refinement. Try sampling
  only if prediction dependencies and representative coverage are preserved.
- Hold final search and packing fixed when comparing statistics passes.
  Measure probability error, second-pass decision changes, total latency,
  memory and matched-rate quality. Test fallback to full analysis on cases
  where cheap statistics consistently fail.

### R10 - Evaluate perceptual texture distortion

- Add a small integer luma texture term to pixel SSE, initially comparing
  weighted transform magnitudes of source and reconstruction. Reuse existing
  transforms where possible. Keep signaled reconstruction unchanged.
- Verify zero weight reproduces baseline bytes. Sweep weights on tuning
  scenes; inspect crops for blur, ringing, noise amplification and damage to
  smooth gradients. Compare final filtered RGB metrics and extra search time.

### R11 - Improve spatial bit allocation (M11)

- Compare local lambda weighting without signaling against M11 segmentation
  and no adaptation. Test cheap edge direction, chroma gradients, residual
  energy and texture features individually before trying more segments.
- Include segment-map and header costs. Check uniform regions, partial
  macroblocks and quantizer limits. Confirm signaled quantizers match inverse
  reconstruction via decoder dumps. Use R03 maps to explain gains and losses
  at matched bytes, especially on gradients, text and noisy scenes.

### R12 - Batch and vectorize measured hot kernels

- Reprofile after search changes. Use R02 evidence and generated assembly
  to select kernels, for example forward transforms, quantization, SSE or
  DC refinement (M21). Compare scalar precomputation and batching independent
  candidates with NEON or AVX2 where supported. Keep a portable scalar path.
- Differentially test rounding, clipping, signed extremes, tails and ties.
  Require byte-identical full encodes. Report kernel and end-to-end timings
  on native hardware, including dispatch, packing and lost pruning opportunities.

### R13 - Learn when extra search pays off (M28)

- Extend M28 traces with R04 regret and R05 work counts. Predict expected
  improvement per unit of extra work, not winner recall alone. Start with
  candidate expansion or DC refinement and features already available at
  decision time. Train offline; emit only small integer rules or tables.
- Validate the C decisions against the offline model and fall back to exact
  search on uncertain blocks. Compare with exhaustive search, fixed-six,
  reuse and the best current default, including feature costs. Report tail
  regret, actual time and quality on unseen scenes; retain M28's speed gate
  for shortlist replacements.

---

## Current regression suite

[`make test`](scripts/README.md#routine-tests-commons-photos) checks prepared
Commons PNG inputs through the encoder and both decoders. Use `make test-deep`
for the synthetic milestone baselines, the [quality guardrail](quality.md)
to check heuristic changes, and [features.md](features.md) for new format work.
