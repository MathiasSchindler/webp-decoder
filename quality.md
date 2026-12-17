# Lossy encoder quality measurements

The benchmarks and quality guardrails complement, but do not replace,
the independent decoder correctness checks.

## Lossy encoder experiments at fixed byte budgets

The [encoder benchmark](scripts/benchmark_encoder.py) scores actual
decodable WebP files rather than equating different encoders' quality
settings. It is separate from the historical synthetic quality gate.
Build the native CLIs, put `cwebp`, `dwebp`, and ImageMagick 7 on `PATH`,
and prepare both Commons splits:

```sh
python scripts/prepare_commons_corpus.py
python scripts/prepare_commons_corpus.py --split evaluation
python scripts/benchmark_encoder.py --out-dir build/test-artifacts/lossy-tuning \
  --edges 896 --variant 'entropy=--bpred-rdo-signal entropy' \
  --variant 'reuse=--rdo-reuse' --sharp-reference --profile \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2
```

Freeze settings after tuning and repeat with `--split evaluation` and a
new output directory. `--corpus-dir` points at the selected split's root
when it is stored elsewhere. The runner verifies the prepared PNG hashes
against its provenance, produces simple lossy VP8 WebP, requires pixel
parity between `dwebp` and our streaming decoder for every candidate,
and does not download tools or photos. Both decoded metrics and reference
comparisons use the same `dwebp` RGB reconstruction.

Use the optional `--butteraugli` and `--ssimulacra2` adapters with the
[libjxl release tools](https://github.com/libjxl/libjxl/releases), which
include native Windows ARM64 builds. These score the original prepared
RGB8 PNG and a lossless PNG of the oracle's output. They are benchmark
tools only, not encoder dependencies. RGB PSNR uses ImageMagick.
`--rank` chooses the budget-selection metric; the default prefers
SSIMULACRA2, then Butteraugli peak, then PSNR. Higher is better except for
all Butteraugli distances. The libjxl secondary `3-norm:` is recorded
separately as `butteraugli_3norm` when present, not substituted for peak.
Scalar-only Butteraugli tools still work. `--rank butteraugli_3norm`
requires the secondary output. Budget winners carry all measured scores.
Keep metric versions fixed within a comparison; the upstream Butteraugli
results are not a replacement for the historical guardrail's scores.

| File | Contents |
|---|---|
| `samples.csv` | Actual size, file hash, scores, and warm, interleaved encode-only CLI timing for every sampled quality and configuration |
| `budgets.csv` | Best measured file **at or below** each budget per configuration, utilization, and an explicit `unreachable` status where no point fits |
| `curves.csv` | Each variant against `ours`: matched-log-rate score change and matched-score byte change from non-dominated points; intervals and missing overlap are explicit |
| `profile.csv` | Optional stage and sample counters from a separate encode checked against the timed output |
| `run.json` | Scene split, machine, settings, tool paths and SHA-256 hashes, optional package versions and display |

### Perceptual diagnostics and promotion screen

No additional dependencies are needed for the ordinary benchmark or
the review script. For `--regions` install NumPy; for `--cvvdp` and
`--iw-ssim` use an isolated Python with compatible PyTorch wheels.
Tested with x64 CPython 3.12 on Windows ARM64:

```sh
python -m pip install numpy==1.26.4 torch==2.6.0 torchvision==0.21.0 cvvdp==0.5.7 piq==0.8.0
python scripts/benchmark_encoder.py --split validation --edges 896 \
  --q 20 40 60 75 90 --runs 1 --timeout 45 \
  --variant 'confident=--photo-trial confident' \
  --variant 'adaptive-band=--photo-trial adaptive-band' \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 \
  --regions --hotspots --cvvdp --display standard_fhd --iw-ssim \
  --out-dir build/test-artifacts/iqa-validation
python scripts/review_encoder.py build/test-artifacts/iqa-validation \
  --out-dir build/test-artifacts/iqa-validation/screen
```

These optional offline metrics run in-process on CPU outside encode timing.
`--timeout` covers each external command, not Python tensor operations.
ColorVideoVDP (`cvvdp`, JOD) and PIQ's `iw_ssim` take the unresized test
and reference RGB8 pixels normalized to [0,1]. PIQ converts to luma;
use images large enough for its five scales (short side >=161). Only
compare the same versions and CVVDP display profile. Set `--rank cvvdp`
or `--rank iw_ssim` explicitly to optimize a budget for one of them.

`--regions` needs a Butteraugli CLI supporting `--rawdistmap`. It reports
nearest-rank P99 and P99.9 (`butteraugli_p99`, `butteraugli_p999`) plus
the largest mean distance over **all** sliding 8, 16 and 32 pixel squares
(`butteraugli_worst8`, `butteraugli_worst16`, `butteraugli_worst32`).
Use the full available extent on axes shorter than the window. Combine
with `--hotspots` to also count the percentage of map pixels worsening
or improving by more than .35 versus `ours` at the same q. These are
diagnostics, not just-noticeable differences. For refinement omit
`--hotspots`; the absolute regional scores still work.

The [review script](scripts/review_encoder.py) compares each variant
against `ours` (override with e.g. `--baseline pair`). It excludes inputs
identical throughout the grid, collapses repeated input hashes and
keeps the splits separate. Results describe **changed inputs**, not the
expected gain on an arbitrary photograph.

* `matches.csv`: nearest measured trial file per baseline grid point,
  breaking size ties by q proximity then lower q. Only matches within
  +/-1% get score deltas. Larger misses remain listed. This is not a
  strict byte cap; use `budgets.csv` for that. Matching can reuse a file.
* `intervals.csv`: trial minus baseline in native units. `curve` uses
  each metric's non-dominated frontier over common log-bytes; `matched`
  averages actual matched deltas within each input. Both average sizes
  within `scene_group` (falling back to scene ID), then report equal-weight
  scene mean, median, min, max and a 95% percentile interval for the mean
  from 5,000 original-scene bootstrap draws (seed 37). No interval for a
  single scene. Check scene counts; non-overlapping curves are excluded.
* `review.csv`: preliminary quality screen. Require six changed scenes
  with curves for each of S2 and 3-norm. Both intervals strictly worse
  means regression; matched peak or regional increases above .35 trigger
  inspection, not an automatic rejection. Regional flags compare worst
  window scores, not necessarily the same location. A candidate needs
  both curve intervals strictly better, regional diagnostics, >=50%
  matching coverage, six matched scenes per primary metric and no
  opposing matched mean or clear CVVDP/IW-SSIM curve loss.

These thresholds are engineering choices, not statistical guarantees.
Small samples, selecting among multiple trials, and revisiting known
splits can overstate certainty. Freeze a candidate and repeat on fresh
originals, inspect flagged regions at normal size and magnified, compare
actual caps, and separately verify native latency, memory and decoder
parity before changing defaults. No weighted composite or automatic promotion.

### Photographic reevaluation

At edge 896 with the above q grid, `confirm` also included `gradient-stable`,
`detail-tie` and `low-band`. `lowkey` used q6/20/40/60/75/90 and
`directional-edges`, `directional-pair`, `directional-tight` and
`directional-retain`. All runs included cwebp m4, S2, peak, pooled BA
and regions. CVVDP and IW-SSIM were measured on validation and a separate
q20/40 pair/retain replay of both flowers. One timing sample per encode:
quality only. Means below are matched-log-rate changes on changed scenes.

| Split / trial | Scenes | S2 | BA 3-norm | Actual matches | Screen |
|---|---:|---:|---:|---:|---|
| confirm / gradient-stable | 8 | +.431 | +.00008 | 40/40 | Inconclusive |
| confirm / detail-tie | 7 | +.424 | -.00177 | 35/35 | Inconclusive |
| confirm / confident | 6 | +.245 | -.00114 | 30/30 | Candidate |
| confirm / adaptive-band | 8 | +.252 | -.01536 | 17/40 | Peak review |
| confirm / low-band | 8 | +.085 | -.00687 | 5/40 | Inconclusive |
| validation / confident | 3 | +.070 | +.00036 | 15/15 | Too few scenes |
| validation / adaptive-band | 6 | +.239 | -.01608 | 13/30 | Regional review |
| lowkey / edges | 5 | +3.166 | -.24192 | 10/30 | Too few scenes |
| lowkey / pair | 5 | +3.390 | -.25629 | 11/30 | Too few scenes |
| lowkey / tight | 5 | +3.197 | -.24565 | 11/30 | Too few scenes |
| lowkey / retain | 5 | +3.385 | -.25628 | 11/30 | Too few scenes |

For `adaptive-band`, validation mean CVVDP +.02076 and IW-SSIM +.000441
agree with S2 (+.239, 95% CI +.079 to +.405) and BA 3-norm (-.01608,
CI -.01988 to -.01229). At 467113 q90 peak rose .355 while all three
worst-window scores improved. At 49865268 q20 peak rose 1.107 and worst
8x8 rose .447; inspect this before expanding trials. For `retain` versus
`pair`, all 30 lowkey targets matched. Mean real-file S2 -.0021 and
3-norm -.00029 both had intervals spanning zero. Fritillaria q20 worst
8x8 rose .394 but worst 32x32 only .00067. No default changes.

### Matched-size follow-up for R27-R37

Reused existing images only. These are repeated screens, not independent
confirmation. Deltas are trial minus default, aggregated by original scene
among scenes with changed output. Positive S2 and negative Butteraugli
3-norm are better. Curve results use common log-rate support; matched
results use actual files within 1% and exclude unmatched targets.

**R27-R29 (`confident`).** At 896px, 57 images from training, tuning,
evaluation, validation, holdout, fog and confirm gave these curve means:

| Grid | Changed scenes | S2 (95% scene interval) | BA 3-norm (95% scene interval) |
|---|---:|---:|---:|
| q20/25/40/50/60/75/90 | 38 | +.147 [+.104,+.192] | -.00012 [-.00046,+.00022] |
| every q1-24 | 38 | +.355 [+.266,+.453] | -.00606 [-.00852,-.00396] |
| 1920px instead, q6/15/20/25/40/60/75 | 13 | +.250 [+.140,+.376] | -.00331 [-.00564,-.00123] |

The 1920px subset (22 evaluation, validation, holdout and confirm images)
passed with 91/91 matches and no warnings. Different grids and scene
mixes do not establish a resolution threshold. All 1,368 low-q comparisons
had identical byte counts. Eight peak warnings included one regional
warning: confirm 19558290 q7, 2,736 bytes, peak 7.228 to 8.266 (moved
from 442,310 to 254,320), worst 8x8 +.380, 3-norm +.0157. S2 +.604,
CVVDP +.0102 and IW-SSIM +.00066 favored the trial overall. Training
29390726 q10 also split the metrics (peak +.382, worst 8x8 +.243,
CVVDP +.0058, IW-SSIM +.00021); requiring no sampled SSE loss and a
minimum candidate level of 15 reproduced that peak. Inspect these crops
before changing the policy. Four rotated warm repeats on validation and
confirm at 896px q6/15/20 (168 pairs) gave median wall/cycle/peak
working-set ratios 1.015/1.011/1.000.

**R30.** On 14 confirm and validation images at 896px q20/40/60/75/90,
`adaptive-band` matched 30/70 targets (S2 +.392, 3-norm -.0211).
Protecting only the finer segment matched 44/70 (+.229, -.0128);
milder protection matched 59/70 (+.187, -.0136). These are different
subsets. At 49865268 q20 the finer-only probe removed the worst-8x8
warning but lost .0083 CVVDP and .00042 IW-SSIM versus default, whereas
adaptive gained .0074 and .00065. Finer-only also raised the peak .395
on 44822854 q20; mild raised worst 8x8 .560 on 603500 q20.

**R34/R37.** On 18 previously switched 896px dark scenes, start from
q6/15/20/25/40/50/75/90 and step trial quality toward each target size
until crossing or reaching q2/100. This is not an exhaustive search.

| Trial | Matches | Matched S2 | Matched BA 3-norm | Peak / regional warnings |
|---|---:|---:|---:|---:|
| `directional-pair` | 107/144 | +3.834 | -.2642 | 4 / 0 |
| `directional-retain` | 106/144 | +3.852 | -.2652 | 3 / 0 |
| Retain plus adaptive band (probe) | 103/144 | +3.987 | -.2797 | 3 / 1 |

Pair improved to 107 matches from 20 on the sparse grid. All four peak
warnings improved S2 and 3-norm, including 68178433 q20 vs q19 and q40
vs q40. The combined probe worsened Alleyway q6 vs q4 worst 8x8 by .583.
Comparing retain directly against pair on the original grid (112/112
matches on 14 changed scenes), S2 +.0012 and 3-norm -.00044 both had
intervals spanning zero, with one peak and one regional warning. Do not
infer an incremental gain by subtracting the table rows. Keep these
trials opt-in; the spectral variants and combination were scratch probes.

### Peak inspection and content-band

Replayed the six flagged 896px pairs (all twelve hashes verified).
Compare 96x96 source/default/trial crops at 2x nearest-neighbor, centered
on the trial peak. The columns below are changes in **mean Butteraugli
at the same position**, not differences between independently maximized
windows. This is visual inspection, not a blinded observer study.

| Scene | Default/trial q | Trial peak x,y | 8x8 | 16x16 | 32x32 | Observation |
|---|---|---|---:|---:|---:|---|
| 67308662 | 20/18 | 333,419 | +.533 | -.007 | -.134 | Petal seam changes slightly; surrounding shading holds up. |
| 68178433 | 20/19 | 120,475 | +1.972 | +.590 | +.097 | Lower orange petal tip softens into black; most convincing local loss. |
| 68178433 | 40/40 | 449,112 | +.841 | -.014 | -.288 | Small highlight change, not a broader loss of petal detail. |
| 67302561 | 75/73 | 673,355 | +.645 | +.367 | +.167 | Subtle change in the yellow-green vein and shading, not a missing contour. |
| 19558290 | 7/7 | 254,320 | +.658 | +.186 | +.078 | Slightly harder steps on the snowy ridge; both are already blocky. |
| 29390726 | 10/10 | 545,180 | +.186 | +.113 | +.014 | Minor cap edge change; color bleed is visible in both. |

The first four use `directional-pair`, the last two `confident`. The
Freesia q20 difference is local (64x64 mean -.095) but worth addressing;
the two filter warnings alone are weak evidence of a visible preference.

**Filter cost.** Cache SSE and lost detail per sampled edge for the three
possible tap choices. This does not change the candidate set, sample or
policy. All 1,026 baseline and confident hashes matched at q6/7/10/15/20/
40/60/75/90 on the same 57 inputs. ARM64 median profiled auto-filter time
on 14 validation/confirm photos q6/15/20 fell from .583 to .470 ms
(default) and 1.333 to .521 ms (confident). In separate unprofiled runs
(four rotated warm repeats, 168 pairs), confident vs same-build default
went from +.75% cycles to +.14%, +1.00% wall to +.09%, unchanged peak
working set. New vs old default was +.28% cycles and +.32% wall; do not
infer an end-to-end speedup from the stage timing.

**R30 `content-band`.** Existing 896px q20/40/60/75/90 grid. An initial
smooth-block bypass with low-band-only protection for edges and texture
had four matched regional warnings. Restricting edits to the finer segment
and bypassing high mixed gradients instead gave these results:

| Splits | Changed scenes | Curve S2 / BA 3-norm | Actual matches | Matched S2 / BA 3-norm | Peak / regional warnings |
|---|---:|---:|---:|---:|---:|
| validation + confirm | 14/14 | +.139 / -.00793 | 43/70 | +.231 / -.01261 | 1 / 0 |
| evaluation + holdout + fog | 11/12 | +.200 / -.00988 | 35/55 | +.261 / -.01408 | 1 / 0 |

Both curve metrics' scene-bootstrap intervals exclude zero on each screen.
At 49865268 q20 worst 8x8 went from +.447 for adaptive to -.013 for
content vs default, but peak still rose .350 and 3-norm .0206. Inspect
44822854 q20 and 165214832 q40 (+.580 peak, +.0601 pooled) before
promotion. Adaptive had no matched warnings on the second screen but
only 32/60 matches. Three rotated warm repeats on validation/confirm
q20/40/75 gave median cycle ratios 1.055 content, 1.073 adaptive vs
default. Keep both opt-in.

### Coarse photo filter promotion

The earlier screens used edge SSE as the baseline. As of this follow-up,
automatic photo search uses `confident` at q1-24, not q0 or q25+.
Use `--loopfilter-auto` to reproduce the old automatic filter. The
promotion changes only filter selection: 405 of 1,368 outputs changed
at 896px, none in length. All 1,368 new hashes matched the prior trial,
all 1,368 overrides matched the old default, and all 342 q25+ controls
and 154 mixed-quality 1920px outputs matched their expected branch.
Across the 38 changed scenes, matched mean S2 +.432 and BA 3-norm
-.00683 include unchanged q values. The local warnings documented above
remain; the broader quality grid did not justify extending the policy.

**R34.** Reassigning the dark block below Freesia's petal to the finer
segment did not itself fix the contour. The same unfiltered pixels
were blurred by level 48 instead of 24. A general gradient penalty
introduced two regional warnings vs pair. Instead, `directional-silhouette`
guards just automatic boosts across the upper HEV threshold. At 68178433
q19, both files are 8,440 bytes. At (120,475), mean 8x8 BA fell from
4.716 to 2.768 (default q20: 2.744); 16x16 fell from 3.407 to 2.328.
The peak moved to (447,109), not eliminated. Reusing the same brackets
on 18 switched photos gave 107/144 matches vs default, S2 +3.855,
3-norm -.26565, four peak and zero regional warnings.

Against pair directly, q2-35 changed 60/612 files across six scenes,
all equal size. Among changed files, mean S2 +.317, peak -.077,
3-norm -.01613 (58/60 better), worst 8x8 -.081. Maximum increases
were .270 peak and .121 worst 8x8. This is a development screen, not
60 independent scenes. Keep both directional options experimental.

**R30.** On ARM64 the spectral quantizer now skips the scalar AC loop
only if the largest magnitude is strictly below the smallest band
threshold. With `--loopfilter-auto`, scalar and NEON builds each matched
all 260 prior adaptive/content hashes. Six rotated warm repeats on 14
validation/confirm inputs at 896px q20/40/75 (252 pairs per comparison)
reduced median extra cycles vs same-build baseline from 7.21% to 3.59%
for adaptive and 5.16% to 2.32% for content, unchanged peak memory vs
each previous trial. With the **new default** on the five-quality grids
above, content matched S2 / 3-norm were +.239 / -.01274 (43/70) and
+.261 / -.01419 (35/55). Each screen still had one peak warning and no
regional warnings. The optimization is enabled; the trials remain opt-in.

### Reading rate and timing reports

`ours-envelope` selects across our tested flags and quality values. Its
`grid_encode_ns` is the sum of candidate median encode times, not an
online search time or a single encode time. A coarse grid can miss nearby
files and leave unused bytes; inspect utilization and rerun a denser
`--q` grid before concluding that one configuration dominates. Do not
compare emulated `cwebp` times against native encoder times as a speed
claim. Inspect worst cases and disagreement between perceptual metrics,
not just the aggregate score.

Use `--refine-radius 2` to probe nearby integer quality values around
the best and the closest-size grid samples for each cap. This adds a
bounded number of candidates without assuming monotonic size or score.
`--keep-winners` replays each winning encode, checks its hash and strict
byte cap, and saves it with a relative path in `budgets.csv`. To measure
a previous native build under the same conditions, use
`--baseline-encoder`; it is not included in the candidate envelope.

### Fit and inspect an encoder shortlist

```sh
python scripts/train_encoder_shortlist.py --out-dir build/test-artifacts/shortlist
```

`--rdo-trace` logs the ten SATD scores and their exhaustive RDO costs for
sampled B_PRED blocks, with pass, macroblock, block position, and
qindex. The fit script chooses a SATD gap on the tuning scenes only,
then compares recall, regret, and candidate count against a fixed-six
SATD shortlist on the evaluation scenes. The trace pass is not suitable
for timing. Try the fitted threshold using `--rdo-shortlist-gap N` in
regular, untraced encodes. If quality is high (qindex below 12), the
shortlist falls back to exhaustive search.

## Photography trials

For the [perceptual preset](encoder.md#perceptual-photo-preset), compare
the complete policy against the automatic default, then isolate the filter,
spectral selection and local allocation. For example:

```sh
python scripts/benchmark_encoder.py --split validation --edges 896 --q 25 50 75 90 \
  --variant 'mix=--photo-trial perceptual' --variant 'soft=--loopfilter-soft' \
  --variant 'spectral=--photo-trial spectral --loopfilter-soft' \
  --variant 'local=--photo-trial spectral-local --loopfilter-soft' \
  --variant 'chroma=--photo-trial spectral-chroma --loopfilter-soft' \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 --profile \
  --timeout 30 --out-dir build/test-artifacts/preset-validation
```

`--profile` reports the signaled `filter_level`. Check it before attributing
differences to search. The soft cap can still select a lower level; pin
`--loopfilter` on both sides for the fixed qindex control. Use `--photo-trial
exact` for byte comparisons and `--photo-trial strong` for the stronger R15
distortion penalty. For dense exception checks use q25 through q90 by fives
(holdout: 25,35,45,50,55,65,75,80,85,90). Use `--trial perceptual` with
the separate budget driver below to test real caps rather than interpolating.

See [R14-R26 results and trial names](encoder.md#r14-r26-photography-trials).
Use a new directory for each benchmark. Keep the native encoder binary
fixed across label collection and fitting. For example, with reference
tools on PATH and the research build:

```sh
python scripts/prepare_commons_corpus.py --check-splits
python scripts/prepare_commons_corpus.py --split fog
python scripts/benchmark_encoder.py --split fog --edges 896 \
  --scene commons-144326188 --scene commons-112478100 --scene commons-97364279 \
  --q 25 50 75 90 --variant 'local=--photo-trial local' \
  --variant 'joint=--photo-trial joint' --variant 'y2=--photo-trial y2' \
  --variant 'chroma1=--photo-trial chroma1' --profile --timeout 25 \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 --out-dir build/test-artifacts/fog
python scripts/compare_encoder_maps.py --split fog --scene commons-97364279 \
  --edges 896 --q 65 --features --conversion build/enc_conversion --out-dir build/test-artifacts/forest-map
python scripts/train_encoder_shortlist.py --training-split training --validation-split validation \
  --edges 896 --q 25 50 75 90 --audit-flags='' --out-dir build/test-artifacts/photo-trace
```

`features.csv` is in the same raster order as `ours.csv`; match x/y to
origin_x/origin_y. `--conversion` tests baseline, sharpened and one/two
feedback iterations and checks non-increasing RGB SSE for the latter.
For entropy-signaled traces `adaptive_trials` records the four-mode
expansion decision, not the proxy-mode decision. Traces remain exhaustive.

For R25 use `benchmark_encoder.py` twice with `--split training` then
`--split validation`, `--edges 896 --q 35 65 85 --ssimulacra2 ssimulacra2
--variant 'edit=--photo-trial edit' --variant 'trellis=--photo-trial trellis'`.
The reported pilot selected training IDs 120022105, 130975041, 147436965,
154349123, 157329464 and validation IDs 16616059, 18866608, 217850,
44822854, 46388947 (use `--scene commons-ID` for each). Then:

```sh
python scripts/fit_photo_policy.py --encoder build/encoder build/test-artifacts/training build/test-artifacts/validation
python scripts/encode_budget.py --encoder build/encoder --cap 65228 --timeout 25 \
  images/commons/evaluation/prepared/chinnathurai-church-le896.png build/capped.webp
```

The fit reports the split rule, decisions by input hash and regret; it
does not modify the encoder. The separate budget driver requires a new
output path and reports JSON with every attempt, elapsed time and peak
child working set on Windows. `--trial local`, `three`, `four`, `lambda6`
or `lambda8` changes one allocation decision. A failed search means no
tested candidate fit, not proof that the cap is impossible.

## R27-R40 reproduction

See the [trial results and limits](encoder.md#r27-r40-photographic-trials).
Prepare the six development splits, `confirm` and `lowkey` as described in
[images/README.md](images/README.md). Use a fresh output directory per run.
With the reference tools on PATH and `S2` and `BA` pointing to the metric
executables, repeat for `training` and `validation`:

```sh
split=training
python scripts/benchmark_encoder.py --encoder build/encoder --decoder build/decoder \
  --split "$split" --edges 896 --q 25 50 75 90 --runs 1 --timeout 60 \
  --variant 'adaptive-band=--photo-trial adaptive-band' \
  --variant 'close-pair=--photo-trial close-pair' \
  --ssimulacra2 "$S2" --butteraugli "$BA" --out-dir "build/r39-$split"
```

Add `--variant 'NAME=--photo-trial NAME'` for each other trial in the
results table. Use `--edges 320 896 1920` for `detail-tie` and `perceptual`;
use the paired method described under [deblocking](encoder.md#r27-r29-deblocking-and-resolution)
when sizes are identical. For R34 compare `directional`, `force` and
unflagged on `training`, `evaluation` and `lowkey` at 896 and 1920 with
`--profile`; separate changed and unchanged inputs by `photo_policy`.
Recheck changed cases with `--q 25 30 35 40 45 50 55 60 65 70 75 80 85 90`.
Do not count identical non-upscaled inputs twice.

For the follow-up, use `confident` on `confirm` at 896 and 1920, with
q25..90 step 5 at 896 for 11301841 and fog 146881886. Repeat `low-band`
and `chroma-target` at 896 on `confirm` and the 11 original `adaptive-band`
curves with BA delta >.05. For `directional-balanced` use the eight
switched training/lowkey photos, excluding duplicate resize hashes:
q1/2/5/9/15/20/25/35/40/50/75/90 at 896 (all q1..25 plus 35/40/50/75/90
for 67308662), q1/2/25/50/75/90 at 1920. Report individual equal-q
losses separately from overlapping frontier averages.

For spatial R34 diagnostics add `--hotspots` with a Butteraugli CLI supporting
`--rawdistmap` (little-endian grayscale PFM). Keep `--refine-radius 0` so
every variant has a same-q default. For example:

```sh
python scripts/benchmark_encoder.py --encoder build/encoder --decoder build/decoder \
  --split training --scene commons-120022105 --edges 1920 --q 6 --runs 1 \
  --variant 'balanced=--photo-trial directional-balanced' \
  --variant 'edges=--photo-trial directional-edges' \
  --variant 'peak=--photo-trial directional-peak' \
  --butteraugli "$BA" --hotspots --timeout 60 --out-dir build/r34-peak
```

In `samples.csv`, `peak_x,peak_y` locate each encode's own worst pixel
(zero-based from the top left), `baseline_at_peak` samples the default
map at that location, and `peak_mb_delta` averages candidate minus default
over the containing 16x16 block clipped to the image. A positive delta
means worse. These are not matched-size comparisons. Join to `--photo-trial
features` by rounding each coordinate down to a multiple of 16.

For the localized RDO comparison pool the two R34 grids before computing
frontiers. Use `decoder -dump_mb output.webp 3797` for the 1920 q6 case.
The independent screen used the Commons Lanczos recipe at 896 and
q2/6/15/25/40/50/75/90. The five switched Wikimedia Commons originals
are listed below with SHA-256 prefixes (not part of routine downloads):

| File | SHA-256 prefix |
| --- | --- |
| `NASA-Apollo8-Dec24-Earthrise.jpg` | `24fd2a4f833534ca` |
| `PIA17172_Saturn_eclipse_mosaic_bright_crop.jpg` | `85a3dad73b328cdc` |
| `Saturn_during_Equinox.jpg` | `94610a6e483d8b6a` |
| `Saturn_from_Cassini_Orbiter_(2004-10-06).jpg` | `c6fd511d5f7235ff` |
| `Saturn_in_natural_colors_(captured_by_the_Hubble_Space_Telescope).jpg` | `0478f76c0364399a` |

For boundary testing use the same pooled R34 grids with `directional-edges`,
`directional-pair`, `directional-rgb` and `directional-boundary` as separate
`--photo-trial` variants. For the additional terrestrial screen use the
Commons auto-orient, sRGB, Lanczos fit within 896x896 (no enlargement),
stripped 8-bit PNG24 recipe; q2/6/15/25/40/50/75/90. These Wikimedia
Commons originals were measured locally, not added to routine downloads.
SHA-256 prefixes refer to the original JPEGs. Only switched inputs enter
the quality medians.

For the R34 follow-up add `directional-tight`. Select pair BA losses
above .05 at equal q on switched images. For each trial start at that q
and step by one toward the default byte count until an exact hit or
the first crossing. Compare the nearest actual file and the largest
probed file not exceeding the cap separately. This is a local bracket,
not an exhaustive search; q1 may fall back to default search. Decode
with dwebp, verify streaming RGB parity, score BA and S2 against the
prepared PNG, and use raw distance maps for original losses above .35.
For exact timing use `benchmark_encoder_exact.py` with `--split lowkey
confirm --edges 896 --q 25 75 --runs 4 --timeout 35` and pre-trial,
previous and new binaries in the same rotation.

For R37 add `--photo-trial directional-retain` to the pair comparison
on that grid and the same 21 brackets. Compare against both pair and
unflagged encodes. With the lowkey corpus prepared, `smoke_platform.py`
with `--dwebp` also checks the q40 Freesia MB 315 first vertical AC
(zero for pair, +1 for retain) and decoded pixel parity for both.

| File | SHA-256 prefix | Switched |
| --- | --- | --- |
| `Alamsyah_Rauf.jpg` | `4713fecc449550ba` | yes |
| `Alleyway.jpg` | `a5e8ef2a1bfbf2e1` | yes |
| `A_swarm_of_crane_flies.jpg` | `8375dc0950bc6d85` | yes |
| `Downpour_in_New_York.jpg` | `37fb991baf3a373a` | yes |
| `Flower1167.jpg` | `db8da8645dc0bde5` | yes |
| `Kopretina.jpg` | `f8919f3e9cce2c3f` | yes |
| `LotusPondFlower.JPG` | `3b93cb82cf70a2eb` | yes |
| `Lydie_pace-_Portrait.jpg` | `10a48d6de6beee36` | yes |
| `New_York_City_at_night-0.jpg` | `b74a552f78fdb087` | yes |
| `Street_lamps_in_a_foggy_night,_Alameda_Dom_Afonso_Henriques,_Lisbon,_Portugal_julesvernex2.jpg` | `93295a43e6bef57a` | yes |
| `American_Dog_Tick_(Dermacentor_variabilis)_(14447132844).jpg` | `c4d4ba014dced819` | no |
| `A_punto_de_abrirse_(6431797427).jpg` | `baf871b311197b40` | no |
| `Bjorn_(2101258445).jpg` | `0d3ab8190629d465` | no |
| `Cat-elvis-1.jpg` | `2b2e38106b147083` | no |
| `Garlic_Chive_Blossoms.JPG` | `70dadb085ac47ef9` | no |
| `Kitten3.jpg` | `aa0ee92fb6da93c4` | no |
| `Low-key_photography_-_portrait_of_a_young_man.jpg` | `deb78a8242b4b6b1` | no |
| `Mainecoon_Ray.jpg` | `3d789ba3479b298b` | no |
| `Pastis_(2845425429).jpg` | `73960632e5d00b5b` | no |

```sh
python scripts/fit_photo_policy.py --encoder build/encoder \
  --policies adaptive-band close-pair build/r39-training build/r39-validation
python scripts/encode_budget.py --encoder build/encoder --max-effort \
  --cap 65228 --timeout 40 --ssimulacra2 "$S2" --dwebp dwebp \
  images/commons/evaluation/prepared/chinnathurai-church-le896.png build/best.webp
```

The optional maximum-effort driver runs seven independent bounded searches
(`off`, `detail-tie`, `adaptive-band`, `perceptual`, `smooth-map`, `tail`,
`close-pair`). It scores every feasible probe after decoding to PNG, ranks
by SSIMULACRA2 with smaller bytes then lower q breaking ties, and checks
the winning file's SHA-256 and size on replay. It is not exhaustive over
all q values. The timeout applies per subprocess. External scoring is
offline only; neither production encoder nor browser requires these tools.

## Encoder research tools

Compare the automatic default with `--variant 'legacy=--rdo-legacy'`.
In this direction `curves.csv` reports legacy minus automatic for scores
and legacy / automatic for ratios. To investigate a case, repeat `--scene`
for each scene ID in one split, for example:

```sh
python scripts/benchmark_encoder.py --split training --scene commons-29390726 \
  --scene commons-177573105 --scene commons-3603786 --edges 896 \
  --q 25 50 75 90 --variant 'legacy=--rdo-legacy' \
  --variant 'trial=--rdo-single --rdo-fractional --bpred-rdo-signal entropy --segmentation-detail --bpred-rdo-lambda-mul 7' \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 --out-dir build/test-artifacts/outliers
```

Use `--split evaluation --scene elbrus-milky-way` for the fourth case.
See [automatic photo search](encoder.md#automatic-photo-search) for the
selection rule. Shortlist fitting pins `--rdo-legacy` because its proxy
bounds require both passes. Use `--audit-flags=''` to audit the actual
automatic default without fitting.

Use [the research splits](images/README.md#research-splits). Keep separate
output directories for each run. `--reference-methods 0 2 4 6` adds three
speed/quality references to method 4. In `curves.csv`,
`matched_score_time_ratio` compares trial / default CLI time on the common
score interval. It integrates log time on the same non-dominated samples
as the size comparison, not the fastest time at each score.

```sh
python scripts/benchmark_encoder.py --split validation --edges 320 896 \
  --q 25 50 75 90 --runs 3 --profile --baseline-encoder PATH_TO_OLD_ENCODER \
  --variant 'single=--rdo-single' --variant 'fractional=--rdo-fractional' \
  --variant 'combined=--rdo-single --rdo-fractional' --variant 'adaptive=--rdo-adaptive' \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 --out-dir build/test-artifacts/validation
python scripts/benchmark_encoder_exact.py --baseline PATH_TO_OLD_ENCODER \
  --variant 'current=PATH_TO_CURRENT_ENCODER' \
  --variant 'early=PATH_TO_CURRENT_ENCODER --rdo-early-i16' --out build/test-artifacts/exact.csv
python scripts/train_encoder_shortlist.py --training-split training --validation-split validation \
  --edges 320 --q 25 50 75 90 --out-dir build/test-artifacts/fit
python scripts/compare_encoder_maps.py --split evaluation --scene elbrus-milky-way \
  --conversion PATH_TO_ENC_CONVERSION --out-dir build/test-artifacts/maps
```

The exact runner checks hashes for warmup and measured encodes. On Windows
ARM64 it also records process cycles and peak working set. Use `--profile`
separately: analysis + assembly approximates the YUV-to-VP8 path (include
segmentation if enabled); add RGB conversion for RGB input. These stage
times exclude process startup and output. Profiling keeps first-pass arrays
longer to compare decisions; don't use it to estimate production memory.
`sample_candidates` counts evaluated modes; `sample_pruned` counts those
rejected before rate evaluation, and `sample_skipped_modes` counts modes
not evaluated. `early_blocks` counts remaining 4x4 blocks skipped by I16.
`sample_changed_boundaries` counts sampled macroblocks with a changed
right or bottom luma edge between passes. Divide by half `sample_macroblocks`
for two-pass runs. `changed_b` counts subblock changes only for shared B_PRED
macroblocks; coefficient changes count individual levels.

The map tool searches all integer method-4 qualities for the nearest file
size, records the actual byte gap, checks `webpinfo` and `dwebp`, and emits
per-block CSVs, RGB images, probabilities and a summary. `nz0` through
`nz15` count nonzeros at natural luma coefficient positions; `b0` through
`b15` use sentinel 10 for I16. Error sums exclude padded pixels. The optional
`enc_conversion` tool (`make enc_conversion` on Linux x86-64, `-Research`
on Windows) adds an uncompressed I420 round trip through decoder upsampling.
The reference route timings include file I/O and require byte-identical
`cwebp` output from PNG, RGB (BMP on Windows, PPM elsewhere) and I420.

`--rdo-trace` now also reports per-mode SSE, estimated and replayed token
costs and signaling charges (Q8 bits), incoming coefficient flags, lambda,
winner and the adaptive rule's trial count. The replay uses the pass's
probabilities and actual incoming interval width. It counts normalization
shifts plus an approximate log-range correction, not flushed block sizes.
The chosen path is checked against each final token partition's unflushed
length and range using the final probabilities. Local regret holds the
signal model fixed and does not predict effects on later blocks.

| Dry-run `bpred-rdo` experiment | Behavior |
|---|---|
| `--rdo-single` | Pack first-pass decisions with adapted probabilities |
| `--rdo-fast-first` | Use a two-mode SATD shortlist above the high-quality fallback and proxy rates in pass one |
| `--rdo-fractional` | Keep sub-byte coefficient costs and avoid dry-run flush rounding; with entropy signaling also retain fractional I16, B_PRED and UV mode costs |
| `--rdo-contexts` | Use incoming coefficient activity for Y2, luma and chroma |
| `--rdo-step-lambda` | Derive local I4 and UV lambda from quantization steps; retain common final comparison |
| `--rdo-early-i16` | Stop losing B_PRED branches using accumulated distortion and signaling only |
| `--rdo-texture N` | Add horizontal/vertical Haar magnitude error, weight N/16 (0..16) |
| `--rdo-spatial` | Adjust lambda by local luma activity without signaling segments |
| `--rdo-adaptive` | Allow one extra lambda of regret after the first four modes, except at high quality |

Run these without trellis, lookahead, reuse or SATD shortlist flags. Pass
policies are mutually exclusive and require adaptive probabilities. The
new cost trials bound the lambda multiplier/divisor ratio to 16.

To repeat the [combined policy trial](encoder.md#count-only-search-and-entropy-signaling),
save the previous encoder before rebuilding. Use fresh output paths per split.

```sh
policy='--rdo-single --rdo-fractional --bpred-rdo-signal entropy --segmentation-detail --bpred-rdo-lambda-mul 7'
python scripts/benchmark_encoder_exact.py --baseline PATH_TO_OLD_ENCODER \
  --variant 'final=PATH_TO_NEW_ENCODER' --split validation --edges 896 \
  --q 25 50 75 90 --runs 5 --timeout 25 --out build/test-artifacts/next-default.csv
python scripts/benchmark_encoder.py --split validation --edges 320 896 --q 25 50 75 90 \
  --variant "lighter=$policy" --baseline-encoder PATH_TO_OLD_ENCODER --runs 3 --profile \
  --butteraugli butteraugli_main --ssimulacra2 ssimulacra2 --out-dir build/test-artifacts/next-validation
python scripts/train_encoder_shortlist.py --training-split training --validation-split validation \
  --edges 320 --q 25 50 75 90 --audit-flags="$policy" --out-dir build/test-artifacts/next-audit
```

The exact runner accepts `--flags="$policy"` to apply identical settings to
both binaries, e.g. to isolate the entropy bound. It records executable
hashes and flags per row. The trainer's `--audit-flags` skips proxy-specific
shortlist fitting and reports only observed passes. Its `signal_bound_fraction`
is the fraction of all ten modes whose signal alone cannot beat a preceding
mode in natural order. It is not a time saving or a measured skip count.

### December 2026 pilot at 896 pixels

The first run used qualities 20 through 90 in steps of 10, caps of
0.35/0.65/1.2 bpp, and three measured encodes per point on Windows ARM64.
The five configurations were our default, entropy-mode signaling,
shortlist reuse, `cwebp -m 4`, and `cwebp -m 4 -sharp_yuv`.
ImageMagick and the libjxl 0.13.0 metrics ran natively; libwebp 1.6.0 was
x64. All 240 sampled files passed independent pixel parity. The local
reports are under `build/test-artifacts/lossy-first-{tuning,evaluation}`.

| Median SSIMULACRA2 delta under the same byte cap | Tuning | Evaluation |
|---|---:|---:|
| Best of our three configurations vs. our default | +0.79 | +0.04 |
| Our default vs. `cwebp -m 4` | −3.23 | −2.40 |
| SharpYUV vs. plain `cwebp -m 4` | +1.15 | +1.17 |

Each comparison had seven of nine caps where both sides produced a file.
These are **cap-matched**, not byte-matched: the coarse grid sometimes
left considerable space unused. As a cross-check, linear interpolation
on the non-dominated points in log-rate, restricted to each scene's
shared interval within 0.35–1.2 bpp, put SharpYUV at about **−0.52, −0.01,
and +0.33** SSIMULACRA2 points on the three evaluation scenes. The pilot
supports denser search, not a SharpYUV default. Entropy signaling also
varied by scene at equal rate; the evaluation changes ranged from
**−1.57 to +0.29**. Neither entropy signaling nor shortlist reuse changed
median native encode time by more than 1.5% on either split.

The remaining sections describe the historical PSNR and SSIM gate, not
the perceptual benchmark above.

## Goals

- Detect accidental **quality regressions** when changing encoder heuristics (mode decision, quant, tokenization, probabilities, etc.).
- Keep the repo’s core properties:
  - deterministic encoder output from the syscall-only build
  - stable diagnostic test execution via `make test-deep`
- Prefer an in-repo implementation: **C tool** for computing PSNR and SSIM.

## Non-goals

- Matching libwebp/cwebp quality.
- “Perfect perceptual quality” scoring.
- Making the metrics gate a hard correctness oracle (it’s a guardrail, not a spec test).

## Core design choices (must be consistent)

Quality metrics depend heavily on *what* you compare. These choices must remain stable:

1) **Comparison space**
- PSNR uses the 8-bit RGB samples in P6 PPM, both per-channel and
  combined. SSIM uses full-range luma derived from those same RGB samples.

2) **Reference vs distorted**
- Reference: decoded pixels from the input PNG.
- Distorted: pixels obtained by encoding PNG → WebP with our encoder, then decoding WebP back to pixels.

3) **Decode path**
- The quality gate decodes the encoded WebP with `dwebp -ppm`.

4) **Alpha policy**
- The PNG-to-PPM helper ignores alpha, matching the encoder. Composite both
  inputs consistently before comparing visible color over a background.

5) **Pass/fail strategy**
- The gate rejects regressions greater than 0.05 dB PSNR or 0.0005 SSIM
  per image relative to the pinned manifest. It does not require exact
  floating-point results.

## Tools and gate

- Tooling:
  - `build/enc_quality_metrics` (from `tools/enc_quality_metrics.c` + `src/quality/*`)
    - Output: `psnr_rgb=<val> psnr_r=<val> psnr_g=<val> psnr_b=<val> ssim_y=<val>`
  - `build/enc_png2ppm` (from `tools/enc_png2ppm.c`)
    - RGBA policy: alpha is ignored (RGB channels only).

- Gate + baseline:
  - `scripts/enc_quality_manifest.sh` (current metrics)
  - `scripts/enc_quality_check.sh` (guardrail vs baseline)
  - `scripts/enc_quality_expected.txt` (pinned baseline; update via `--update`)
  - Wired into `make test-deep` via `scripts/run_all.sh --deep`.

Frozen SSIM parameters (must remain stable):
- luma: `Y = (77*R + 150*G + 29*B + 128) >> 8` (full-range)
- windowing: non-overlapping 8x8 blocks from (0,0)
- edges: include partial blocks on right/bottom edges
- aggregation: unweighted mean across blocks

All temp files should follow the existing convention: `build/test-artifacts/<script>/`.

---

## Step 1 — PSNR gate

### Definition

For 8-bit pixels with max value $MAX=255$:

- For each channel $c \in \{R,G,B\}$:
  - $\mathrm{MSE}_c = \frac{1}{N}\sum_i (x_{i,c} - y_{i,c})^2$
  - $\mathrm{PSNR}_c = 10\log_{10}(MAX^2 / \mathrm{MSE}_c)$
- The RGB summary uses combined MSE across all three channels.

Special case:
- If MSE is 0, the tool prints `inf`.

### Implementation approach (C)

- Parse P6 PPM (binary) for both images.
- Require exact size match (width/height).
- Compute SSE and MSE using 64-bit integers:
  - per-channel SSE fits within 64-bit for reasonable image sizes (guard with overflow checks).
- Convert to PSNR using double `log10()` (linking `-lm` is acceptable for a tool and does not affect encoder build parity).
- Output a single line:

```
psnr_rgb=<val> psnr_r=<val> psnr_g=<val> psnr_b=<val>
```

### Script gate design

`enc_quality_check.sh`:
- Corpus: `images/synthetic/tiny/png-in/*.png`; the manifest uses `--q 75 --mode bpred`.
- For each input PNG:
  1) Encode to WebP using `./build/encoder --q <Q> --mode <MODE>`.
  2) Decode WebP to PPM via `dwebp -ppm`.
  3) Decode the original PNG to a reference PPM.
     - Use `build/enc_png2ppm` for the reference.
  4) Run `build/enc_quality_metrics ref.ppm out.ppm`.

- Compare against `scripts/enc_quality_expected.txt` with tolerances.

### How to run

- Build encoder and tools: `make all enc_png2ppm enc_quality_metrics`
- Run gate: `./scripts/enc_quality_check.sh`
- Update baseline (intentional quality change): `./scripts/enc_quality_check.sh --update`

### Ad-hoc comparison vs libwebp (cwebp)

For exploratory “ours vs libwebp” comparisons (not part of `make test`), use:

- Prepare the [Commons originals](images/README.md) with
  `python3 scripts/prepare_commons_corpus.py --fetch-only`, then run
  `scripts/enc_vs_cwebp_quality.sh images/commons/originals/*.jpg`.

Defaults (override via env):

- `SIZES="256 512"` constrains max dimension while preserving aspect ratio.
- `QS="30 40 50 60 70 80"` sweeps quality values.
- `MODE=bpred` sets our encoder mode.
- `OURS_FLAGS="..."` passes extra flags to `./build/encoder` (e.g. `--loopfilter`).

This script:
- resizes/normalizes inputs via ImageMagick (`magick`)
- encodes with `./build/encoder --q ...` and `$CWEBP -q ...`
- decodes via `$DWEBP -ppm`
- computes PSNR/SSIM vs the original PNG pixels using `build/enc_quality_metrics`
- prints a per-image summary for:
  - “similar filesize”: quality delta (PSNR/SSIM)
  - “similar quality”: filesize ratio

---

## Step 2 — SSIM gate (C tool)

SSIM is more subjective and has more implementation degrees of freedom; we must pin parameters.

### Definition (single-scale SSIM)

The tool computes SSIM on luma $Y$ using the single-scale form:

$$
\mathrm{SSIM}(x,y) = \frac{(2\mu_x\mu_y + C_1)(2\sigma_{xy} + C_2)}{(\mu_x^2 + \mu_y^2 + C_1)(\sigma_x^2 + \sigma_y^2 + C_2)}
$$

with constants:
- $C_1 = (K_1 L)^2$, $C_2 = (K_2 L)^2$
- $L=255$, typically $K_1=0.01$, $K_2=0.03$

### Windowing

The gate uses the frozen 8x8 uniform windows described above. A Gaussian
window would be a different metric and should not silently replace it.

### Implementation approach (C)

- Convert RGB to luma with `Y = (77*R + 150*G + 29*B + 128) >> 8`.

- Compute SSIM per window using integer sums and double for the final ratio.
- Output:

```
ssim_y=<val>
```

---

## Optional next steps

- Add a Gaussian-window SSIM variant behind a flag.
- Switch the “distorted” decode path from `dwebp -ppm` to our decoder once we want metrics to validate that pipeline end-to-end.
- Define an explicit alpha compositing policy (today: alpha is ignored in the PNG→PPM helper).

---

## Butteraugli-driven lambda tuning (local)

For `bpred-rdo` tuning runs, the lambda sweep script accepts a directory of
images. `images/commons-hq` in the examples is optional local data. The
script supports two objectives:

- `--objective ssim` (default): rank by mean SSIM desc, then mean bytes asc.
- `--objective butteraugli`: rank by mean Butteraugli asc, then mean bytes asc.

Examples:

```sh
# Existing SSIM-oriented ranking
python3 scripts/enc_bpred_rdo_lambda_sweep.py images/commons-hq \
  --sizes 256 --qs 40 60 80 \
  --mul 1 2 3 4 6 8 --div 1 2 3 4 \
  --objective ssim -j 4

# New Butteraugli-oriented ranking
python3 scripts/enc_bpred_rdo_lambda_sweep.py images/commons-hq \
  --sizes 256 --qs 40 60 80 \
  --mul 1 2 3 4 6 8 --div 1 2 3 4 \
  --objective butteraugli -j 4
```

Notes:

- Butteraugli mode uses the repo-local `./butteraugli_nolibc_png` binary.
- It evaluates `build/encoder` output decoded with `build/decoder -png`
  against a resized PNG reference.
- For ImageMagick inputs, PNG conversion is forced to PNG24 for compatibility with the in-repo PNG reader.
