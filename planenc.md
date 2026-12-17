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
- `--loopfilter-auto` pins edge-SSE selection without the q1-24 automatic
  photo detail tie-breaker. `--loopfilter` forces the fixed qindex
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
| R14 | Classify photographic activity and texture | [P1 - Feature maps measured][cycle2] | `src/encoder/enc_segmentation.c` |
| R15 | Measure frequency-weighted transform distortion | [P1 - Spectral quantization opt-in][preset] | `src/encoder/enc_transform.c`, `src/encoder/enc_recon.c` |
| R16 | Adapt perceptual RDO to local contrast | [P1 - Masking regressed][cycle2] | `src/encoder/enc_recon.c` |
| R17 | Improve candidate ordering and exact pruning | [P1 - Combined bounds exact, latency noisy][preset] | `src/encoder/enc_recon.c` |
| R18 | Recalibrate rate-distortion optimized quantization (RDOQ) | [P1 - Joint and Y2 tested; tuning open][cycle2] | `src/encoder/enc_vp8_tokens.c`, `src/encoder/enc_recon.c` |
| R19 | Test three- and four-segment adaptive quantization | [P2 - Retain two][cycle2] | `src/encoder/enc_segmentation.c`, `src/encoder/enc_vp8_tokens.c` |
| R20 | Allocate bits with continuous local lambda | [P2 - Filter interaction isolated][preset] | `src/encoder/enc_recon.c` |
| R21 | Optimize chroma using decoder reconstruction | [P2 - Combined preset opt-in][preset] | `src/encoder/enc_chroma.c`, `tools/enc_conversion.c` |
| R22 | Distinguish noise, dark detail and natural texture | [P2 - Guard inconclusive][cycle2] | `src/encoder/enc_segmentation.c`, `src/encoder_main.c` |
| R23 | Learn candidate expansion and refinement decisions | [P2 - Expansion missed speed gate][cycle2] | `scripts/train_encoder_shortlist.py`, `src/encoder/enc_recon.c` |
| R24 | Optimize perceptually important coefficients selectively | [P3 - Sparse edits tested][cycle2] | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| R25 | Distill an offline perceptual teacher into integer rules | [P3 - Stump overfit][cycle2] | `scripts/fit_photo_policy.py`, `src/encoder_main.c` |
| R26 | Optimize whole-image rate-distortion and target size | [P3 - Offline bounded search][cycle2] | `scripts/encode_budget.py`, `scripts/benchmark_encoder.py` |
| R27 | Perceptual deblocking | [A - Photo detail tie-breaker default q1-24; sharpness open][trials] | `src/encoder/enc_loopfilter.c` |
| R28 | Stable filter selection | [A - Split-sample and HEV guards default on coarse photos][trials] | `src/encoder/enc_loopfilter.c` |
| R29 | Resolution-aware perceptual tuning | [A - Coarse policy verified at 896 and 1920; no resolution cutoff][trials] | `src/encoder_main.c` |
| R30 | Adaptive spectral quantization | [B - NEON zero-bin shortcut enabled; content-band opt-in][trials] | `src/encoder/enc_recon.c` |
| R31 | Content-adaptive chroma correction | [B - Local correction gate improved PSNR][trials] | `src/encoder/enc_chroma.c` |
| R32 | Quantization-aware chroma correction | [B - Segment reconstruction improves PSNR; BA mixed][trials] | `src/encoder/enc_recon.c` |
| R33 | Local bit allocation | [B - Weak S2 gain; BA regressed][trials] | `src/encoder/enc_recon.c` |
| R34 | Photographic policy selection | [C - ARM64 overhead recovered; selective pair still has matched-size losses][trials] | `src/encoder_main.c`, `src/encoder/enc_segmentation.c`, `src/encoder/enc_recon.c` |
| R35 | Segmentation boundaries | [C - Isolated-ID smoothing neutral][trials] | `src/encoder/enc_segmentation.c` |
| R36 | Decision-specific RD costs | [C - UV discount screened; full fit open][trials] | `src/encoder/enc_recon.c` |
| R37 | Selective coefficient rounding | [C - Junction AC retention fixes Freesia; filtered outlier remains](encoder.md#r37-selective-low-frequency-retention) | `src/encoder/enc_recon.c`, `src/encoder/enc_vp8_tokens.c` |
| R38 | Neighbor prediction lookahead | [D - Close pairs expensive][trials] | `src/encoder/enc_recon.c` |
| R39 | Offline perceptual fitting | [D - Two-policy rule verified; small validation gain][trials] | `scripts/fit_photo_policy.py` |
| R40 | Maximum-effort photo search | [D - Seven-policy offline search tested][trials] | `scripts/encode_budget.py` |

[research]: encoder.md#r01-r13-native-arm64-experiments
[followup]: encoder.md#count-only-search-and-entropy-signaling
[photo]: encoder.md#automatic-photo-search
[cycle2]: encoder.md#r14-r26-photography-trials
[preset]: encoder.md#perceptual-photo-preset
[cycle3]: encoder.md#r27-r29-deblocking-and-resolution
[trials]: encoder.md#r27-r40-photographic-trials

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

### Photography research cycle: R14-R26

P1 is the first priority, P2 builds on those results, and P3 covers
longer-term experiments. Start R14 and R15 together, use them in R16,
and carry their findings into R18-R22. **R17 can proceed independently.**
Apply the [completion and promotion checklist](#completion-and-default-promotion)
to every milestone. Keep production code deterministic, dependency-free C11
without libc. Emit standard VP8 keyframes requiring no decoder changes.

The [first measured pass][cycle2] does not close all of the criteria below.
The [perceptual follow-up][preset] used the fourth fog scene for confirmation.
All 49 originals are now development data. Recheck 164986520 at 896 and
42025729 at 1920 for Butteraugli, and 71367270 at 896 and 115821086 at
1920 for PSNR. Separate the filter decision from the search changes.
Still needed: independent night/high-ISO and portrait data, matched-size
visual review, per-plane lambda fitting, refinement labels, and native x86
measurements. No experimental policy was promoted.

Prerequisites for comparing new policies:

- Make it possible to vary one decision on top of [automatic photo search][photo].
  Explicit tuning flags currently start from legacy settings. Preserve that
  contract and `--rdo-legacy`; verify that a disabled experiment reproduces
  unflagged bytes on both the photo and fallback paths. Record the selected
  policy, binary hash and flags for each measurement.
- Treat the 45 previously consulted originals as development data. Extend
  R01 with fresh, disjoint photographs, including high-ISO and night scenes,
  stars, skin, feathers, fur, foliage, fog, smooth skies, defocused backgrounds
  and saturated edges. Reserve unseen originals for final confirmation.
  Keep the four [previous outliers][photo] as explicit regression cases.

### R14 - Classify photographic activity and texture

- Extend R11's variance and chroma measurements with gradient strength,
  direction consistency, local brightness, high-frequency energy and
  prediction residuals. Reuse existing calculations where available.
- Start in diagnostic mode. Compare feature maps with R03 error maps and
  measure each feature's cost and predictive value on independent photos.
  Retain only features that help downstream decisions beyond variance alone.

### R15 - Measure frequency-weighted transform distortion

- Reuse the forward 4x4 transform. Compare weighted coefficient error and
  magnitude loss separately against pixel SSE and R10's Haar term. Separate
  DC, low and high frequencies; account for I16's Y2 transform.
- Check rankings against actual clipped reconstruction, including rounding
  and saturated pixels. Measure extra work and final filtered RGB quality.
  Do not substitute an approximation for an exact pruning bound.

### R16 - Adapt perceptual RDO to local contrast

- Use R14 activity and contrast to vary the R15 distortion weights. Compare
  with ordinary SSE and fixed weights at the same rate model and lambda.
  Preserve subtle gradients and isolated detail as well as texture energy.
- Confirm zero weight restores baseline bytes. Inspect matched-size crops
  for banding, ringing, waxy skin and exaggerated noise. Report worst cases
  alongside perceptual scores and the added cost per candidate.

### R17 - Improve candidate ordering and exact pruning

- Try likely modes first using neighbors, signaling costs or cheap direction
  estimates. Measure duplicate predictors before caching equivalent work;
  charge each mode's own signaling cost. Preserve original tie order even
  when a later-tested mode ties the incumbent.
- Extend R08 bounds before quantization, DC refinement or rate evaluation
  only where a safe lower bound is established. Differentially test against
  exhaustive search. Require identical bytes and report work avoided and
  net latency including ordering and cache overhead.

### R18 - Recalibrate rate-distortion optimized quantization (RDOQ)

- Rebaseline the guarded AC trellis on the photo policy. Test joint DC/AC
  choices, earlier end-of-block decisions and Y2 optimization separately.
  Compare R15-R16 distortion with coefficient SSE and fit lambda separately
  for I4, I16 and chroma using R04 replay and R07 units.
- Compare full, sparse and selectively enabled trellis. Reconstruct with
  signaled quantizers, check predictor boundaries and measure final bytes,
  perceptual quality and time. Keep expensive quality tradeoffs opt-in.

### R19 - Test three- and four-segment adaptive quantization

- Compare R14-based three- and four-class maps with the current tapered
  two-segment policy and no segmentation. Include all map and header bits.
  Collapse empty or unhelpful classes and bound quantizer deltas.
- Check segment IDs, probabilities and effective quantizers with decoder
  dumps. Test uniform and partial blocks, high-quality size spikes and
  visible transitions between neighboring regions.

### R20 - Allocate bits with continuous local lambda

- Extend R11's activity weighting with a bounded integer lambda scale from
  R14-R16. Compare local weighting alone, segmentation alone and both
  together without changing the signaled reconstruction steps.
- Check neutral-scale byte parity, overflow, spatial consistency and
  whole-image rate drift. Use R03 maps to show where bits moved and whether
  the resulting quality gains justify the extra analysis.

### R21 - Optimize chroma using decoder reconstruction

- Extend the conversion probe to compare gamma-aware downsampling,
  `--chroma-sharp` and bounded iterative chroma correction. Use decoder
  upsampling to estimate RGB error; stop when improvements no longer pay.
- Separate conversion-only gains from gains after quantization and filtering.
  Check neutral colors, skin tones, saturated edges, odd dimensions and
  clipping. Report quality, time and scratch space per iteration.

### R22 - Distinguish noise, dark detail and natural texture

- Test whether R14 features separate sensor noise from stars, fine hair,
  foliage and low-contrast gradients better than the current image-wide
  brightness and size rules. Include bright scenes with dark regions.
- Compare automatic decisions with both forced policies. Measure incorrect
  selections, lost detail, noise amplification and selector cost. Preserve
  the conservative fallback where evidence is weak.

### R23 - Learn candidate expansion and refinement decisions

- Extend R13 traces with R14 features, incumbent cost, neighbor modes,
  coefficient activity and measured work. Predict the benefit per unit of
  time of another candidate, DC refinement or R18 trellis work.
- Fit small integer trees or tables offline. Verify C decisions against
  held-out traces and retain exact search when uncertain. Compare with
  R17 and existing shortlists, including feature cost and tail regret.
  Retain M28's 10% analysis-time target for shortlist replacements.

### R24 - Optimize perceptually important coefficients selectively

- Start from R18 winners. Rank expensive coefficients by estimated visibility
  and test reductions or removal using R16 masking and local reconstruction.
  Account for subsequent predictions, coefficient contexts and filtering.
- Compare local estimates with complete re-encodes. Report perceptual loss
  per byte saved and time per accepted edit. Keep iterative whole-image
  optimization offline or opt-in unless it clears the default gate.

### R25 - Distill an offline perceptual teacher into integer rules

- Use expensive R24 trials or offline perceptual measurements to label
  decisions. Compare a simple heuristic with a small learned table or tree
  using only features available at the production decision point.
- Hold out complete scenes. Verify integer C predictions, bound table size
  and measure runtime, quality and worst-case regret against both teacher
  and heuristic. Require no runtime model files or inference libraries.

### R26 - Optimize whole-image rate-distortion and target size

- Use the fixed-budget harness to establish the best measured result under
  each cap. Test bounded quality search and frame-level lambda adjustment
  before combining them with R19-R20 allocation. Do not assume monotonic
  file size or compare only at equal numeric quality.
- Verify final container bytes against the cap and report unreachable
  targets explicitly. Measure budget utilization, quality gap to the best
  measured feasible result, retries, total time and peak memory. Keep
  target-size operation separate from ordinary quality-based encoding.

---

## Photography research cycle: R27-R40

Run phases A-D in order, isolating changes against the saved unflagged
encoder and then testing their combination. Follow the [promotion
checklist](#completion-and-default-promotion) for each. The 49 previous
originals are development data. Expand towards 150-200 disjoint Commons
photographs including night, portrait and high-ISO scenes. Reserve unseen
originals before tuning. Compare the same scenes at 320, 896, 1920 and,
where available, 3840 pixels; never treat a resize as an independent scene.

Cycle targets, not predictions: median -5% bytes at matched SSIMULACRA2,
-7% at matched Butteraugli and +0.15 dB RGB PSNR at matched bytes, with
at most 5% additional median time and peak memory. Investigate individual
losses over 0.5 S2, 0.05 Butteraugli or 0.05 dB PSNR with denser curves
and matched-size crops. Require no confirmed breaches on independent data.
Retain explicit overrides and check both automatic and fallback paths.

Use the [perceptual promotion screen](quality.md#perceptual-diagnostics-and-promotion-screen)
to separate peak-only warnings from regional damage and compare pooled
Butteraugli with S2, CVVDP and IW-SSIM. A peak warning calls for review,
not a veto by itself. The [matched-size follow-up](quality.md#matched-size-follow-up-for-r27-r37)
and [crop inspection](quality.md#peak-inspection-and-content-band) led to
[coarse photo promotion and an R34 filter guard](quality.md#coarse-photo-filter-promotion).
`directional-silhouette` addresses the lower petal of 68178433 q20;
the remaining peak is on the upper petal. R30
`content-band` remains opt-in pending lower cost and review of 165214832
q40 and 44822854 q20. R34/R37 still need independent switched scenes.

### R27 - Perceptually informed deblocking

The [initial filter and scale tests][cycle3] and [follow-up screens][trials]
are not closure of every criterion below. The eight confirmation and eight
low-key scenes have now been used; reserve new scenes before further fitting.
Prioritize dark-scene q1-25 and matched-size inspection of filter outliers.

Keep the candidate set and sampling fixed. Compare pixel SSE with a penalty
for losing source gradients near block boundaries. Distinguish artificial
steps from genuine edges on gradients, foliage and ringing. Separately test
VP8 sharpness. Measure decoded RGB, filter time and bytes, not just edge cost.

### R28 - Stabilize filter selection

Hold scoring fixed. Prefer gentler levels on near ties; compare finer spacing,
stratified samples and sequential horizontal/vertical filtering. Record level
jumps across adjacent qualities and small changes to R15/R20, especially Kent
q25. Check filter-off, fixed-level overrides and fallback at qindex zero.

### R29 - Resolution-aware perceptual optimization

Repeat the preset comparison on paired resizes. Relate changes to edge
width, neighbor correlation and band energy relative to quantization rather
than dimensions alone. Check both sides of the automatic photo threshold
and recheck the four R14-R26 exceptions before fitting a scale rule.

### R30 - Adaptive spectral quantization

Compare fixed 60/70/80% thresholds with bounded qindex and activity tables
for directional and diffuse detail. Test I4 and I16 separately, keeping DC,
Y2 and signaled reconstruction steps unchanged. Inspect lost lines and ringing.

### R31 - Content-adaptive chroma correction

Compare zero, damped, one and two iterations on neutral areas, saturated
edges and skin. Test local selection against global selection. Measure final
RGB, seams, scratch memory and time; require no change on bypassed inputs.

### R32 - Quantization-aware chroma optimization

Predict which R31 corrections survive the UV quantizer. Compare predicted
and actual token changes, bytes and post-filter RGB against conversion-only
SSE, including Swift, clipping and odd dimensions. Charge the predictor cost.

### R33 - Improve local bit allocation

Separate gradients, isolated edges, repetitive texture and noise in R20's
bounded lambda scale. Pin filtering and segmentation for ablations. Inspect
spatial bit maps and rate drift; verify neutral-scale byte parity.

### R34 - Improve photographic policy selection

Actual byte brackets resolve Lisbon and 120022105 q6 but not 68178433
at 896 q40. No global qindex shift justified. Quarter-lambda lookahead
is faster but still opt-in. ARM64 zero-bin shortcut promoted after exact
replay. [Freesia diagnosis](encoder.md#r34-freesia-hotspot-diagnosis)
isolates a propagated low-frequency AC threshold crossing at q40.
Filter sweeps alone did not clear all four close-size losses. Follow
up under R37; keep directional search experimental.

Compare R14 residual and direction features against brightness/size and
both forced branches. Measure regret on stars, noise, hair, feathers and
graphics. Keep the conservative fallback for uncertain decisions.

### R35 - Optimize segmentation boundaries

Smooth isolated two-class assignments only where distortion and map bits
justify it. Scale deltas by actual quantizer steps. Check decoded IDs, edge
transitions, empty classes and high-quality size spikes against R19.

### R36 - Recalibrate rate-distortion costs

Use R04 replay to fit separate integer costs for I4, I16, Y2, UV, mode
signaling and EOB. Verify prediction error and actual decision regret on
held-out scenes before combining changes; bound arithmetic and table size.

### R37 - Improve coefficient rounding decisions

`directional-retain` tests the first horizontal or vertical unit AC at
mixed-edge junctions. Freesia q40 MB 315 fixed; severe losses vs default
fell from six to five across 372 settings. Next isolate the level-24
filtered peak on 67308662 q20 and validate on new scenes before promotion.

Probe near-threshold coefficients, especially the last nonzero, using token
and EOB costs. Compare with ordinary rounding and full R18 trellis. Check
context propagation, work per accepted change and final decoded quality.

### R38 - Improve inter-block prediction decisions

For close candidates estimate actual next-block prediction error rather
than reweighting boundary SSE. Compare against exhaustive lookahead on
sampled blocks. Check predictor state, raster boundaries, regret and latency.

### R39 - Perceptual optimization through offline training

Fit bounded integer tables or shallow trees for R27-R37 from measured
alternatives, including R40 labels when available. Split by original scene,
compare with simple rules, verify C parity and report worst-case regret.
No runtime model files, inference libraries or holdout tuning.

### R40 - Maximum-effort photographic encoder

Build an opt-in offline search across filter, segmentation, quantization
and coefficient policies under a fixed byte cap. Decode and score actual
outputs, record winning settings for R39 and verify deterministic replay.
Compare with R26, the perceptual preset and tuned libwebp; report misses,
attempts, total time and peak memory. Keep retries out of ordinary encoding.

## Current regression suite

[`make test`](scripts/README.md#routine-tests-commons-photos) checks prepared
Commons PNG inputs through the encoder and both decoders. Use `make test-deep`
for the synthetic milestone baselines, the [quality guardrail](quality.md)
to check heuristic changes, and [features.md](features.md) for new format work.
