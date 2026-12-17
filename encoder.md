# Encoder quality improvement plan (ours vs libwebp)

Date: 2026-01-09

Goal: systematically improve our encoder’s **rate–distortion** performance, measured by our in-repo **PSNR/SSIM** tool, and compared against **libwebp (cwebp)**.

The historical results below used older local photo sets. For new runs, use
the [pinned Wikimedia Commons corpus](images/README.md); the numbers from
different corpora are not directly comparable.

## R27-R40 photographic trials

**Current default:** R27-R29 `confident` is enabled for automatic photo
search at q1-24. `--loopfilter-auto` pins the previous edge-SSE policy.
Explicit filter settings, the perceptual preset, manual search and dark
fallbacks retain their policies. `--photo-trial confident` still tests
the tie-breaker above q24. See [promotion results](quality.md#coarse-photo-filter-promotion).

`--photo-trial directional-silhouette` runs `directional-pair` but retains
the base level when an automatic boost would cross from below 40 to 40
or higher, changing the VP8 high-edge-variance threshold. This applies
only on switched dark photos, without an explicit filter setting.

**Original opt-in screen.** Windows ARM64 Clang -O3,
base `644f433` (`9369b85b0a71`), screening `f8844b4cafed`, final
`467174a5319d`. See [commands](quality.md#r27-r40-reproduction).
The initial 3,528 outputs used q25/50/75/90, the same 49 development photos
and the paired-size method below. All passed dwebp parity, including 1,176
hash matches against earlier default/preset scores. The final build replayed
those controls, all 588 detail-tie files and 136 fitted decisions exactly.
Windows Commons smoke passed; browser sample matched native in three modes.
Linux x86-64 cross-linked (existing unused predictor warning), not executed.

**R27-R29 `detail-tie`.** On the automatic photo path only, consider a
gentler positive level within the R28 near-tie margin, but require a strict
improvement in SSE plus lost-gradient energy. Unlike `gradient-stable`,
gradient loss cannot override a clear SSE winner. Explicit filters bypass
the trial. Small and dark fallback bytes are unchanged, including Swift 320.
No equal-q size changes. Median paired S2 and bytes at matched S2:

| Original set | 320 | 896 | 1920 |
| --- | ---: | ---: | ---: |
| 49 development | unchanged | +.124 / -.49% | +.092 / -.40% |
| 8 new confirmation | unchanged | +.288 / -1.22% | +.105 / -.58% |

The two 896 Butteraugli (BA) misses cleared on a paired q25..90 step-5
grid: 146881886 -.015, 11301841 +.040. But individual losses reached
+.182 at q75 and +.336 at q40 respectively. Do not promote without visual
review and an assessment of these tails. On the eight confirmation photos
at 896 the paired median time ratio was 1.010 (IQR .934-1.060).
The full perceptual preset still missed BA on one confirmation photo at
each larger size and PSNR on two at 1920. A general scale rule remains open.

**R30-R38 screen.** Each row is a separate `--photo-trial NAME` versus
unflagged, not incremental gains. 49 originals at 896; matched-byte median
score deltas, count of BA losses over .05 and matched-S2 rate change.
Time is the median ratio at equal q on the six validation originals,
three rotated repetitions after warmup. Ratios near one are noisy.

| Trial | S2 | BA | PSNR dB | BA misses | Bytes % | Time |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| R30 `adaptive-band` | +.232 | -.044 | -.011 | 11 | -.88 | 1.077 |
| R31 `chroma-gate` | +.065 | .000 | +.119 | 10 | -.30 | 1.060 |
| R32 `chroma-step` | +.007 | .000 | +.069 | 4 | -.03 | 1.046 |
| R33 `allocation` | +.027 | +.016 | -.001 | 17 | -.10 | 1.023 |
| R35 `smooth-map` | .000 | .000 | .000 | 11 | .00 | 1.005 |
| R36 `uv-discount` | +.034 | .000 | +.003 | 5 | -.12 | 1.008 |
| R37 `tail` | +.001 | .000 | .000 | 15 | -.01 | 1.027 |
| R38 `close-pair` | +.183 | -.019 | +.031 | 17 | -.78 | 1.226 |

- R30 narrows the spectral thresholds to 65/70/75 for directional or
  low-gradient blocks relative to the luma step, otherwise 60/70/80.
  `--photo-trial content-band` limits this adjustment to the finer
  (negative quantizer delta) segment of automatic photo search. It leaves
  blocks with mixed second differences above the mean gradient unchanged.
  Directional blocks keep the ordinary upper-band threshold (65/70/70).
  Unsegmented and fallback images use the ordinary quantizer. See the
  [quality and timing results](quality.md#peak-inspection-and-content-band).
  R33 instead adjusts local lambda for directional, smooth or noisy blocks.
- R31 skips near-neutral scenes and corrections below two chroma levels.
  R32 uses `1 + floor(base AC step / 8)` instead, bypassing above six.
  This is a proxy, not a simulation of segment quantization or emitted tokens.
- R35 flips near-threshold interior IDs only if four original neighbors
  agree. R36 reduces UV lambda by an eighth; per-plane fitting is still open.
  R37 tests dropping only a final unit AC in scan order, without full trellis.
  R38 computes actual right-neighbor costs for two candidates within one
  luma lambda of each other. The speed cost rules out default use.

**R34 `directional`.** Reconsider only dark fallback at q>0 and area
>=262144. Require gradient >=4, directional imbalance >=80 and mixed
difference below gradient on at least 1/64 of blocks and 1/6 of active
blocks (gradient >=4). A frame-only 1/8 threshold never fired; 1/16
switched three development photos at 896 but none at 1920. Normalizing
by active area switched the same three at both sizes, leaving Elbrus,
IC10 and the galaxy pair untouched. Freeze before testing eight additional
low-key originals: five switched at 896 and three stayed byte-identical.

| Switched originals only, 896, q25..90 step 5 | S2 | BA | PSNR dB | Matched-S2 bytes |
| --- | ---: | ---: | ---: | ---: |
| Development (3) | +4.367 | -.690 | +.973 | -16.91% |
| New low-key (5) | +4.064 | -.760 | +1.040 | -16.89% |

All 14 distinct switched image/size pairs improved all three dense
curve metrics. Four rotated warm runs at 896 vs saved baseline: changed
wall ratio .754 (IQR .715-.825), cycles .742, peak working set 1.0004;
six bypassed dark photos .971 wall, eight ordinary .996. Equal-q size
growth reached 4.3% at q100. On 67308662, low-q BA changed from +.170
on a sparse grid to -.282 using every q1..25; at q1 alone it worsened
by 1.55 at 5,558 vs 5,466 bytes. Starting at q25 instead would shrink
files 3-13% from q24 to q25 on the switched set. Keep opt-in pending
low-rate visual checks, more night scenes and native Linux timings.

### Follow-up: directional and filter confidence, spectral and UV controls

All four `--photo-trial` options remain experimental. Windows ARM64 -O3
`078aad4b1531` vs `467174a5319d`. These are **retests**, not fresh holdouts.
The final sweep matched 188 archived default hashes and passed dwebp pixel
parity; the final build also replayed all 152 low-band and chroma-target
hashes from the initial screen. Commons smoke passed. No native Linux or
visual sign-off. Positive S2 and negative Butteraugli (BA) are better.

`directional-balanced` retains fallback at q0/1. Only newly routed dark
photos use lambda 6 and segment strength capped at 2 rather than 7 and 4.
On eight switched originals at 896 and six distinct larger resizes:

| Long edge | Median matched-byte S2 | BA | PSNR dB | Matched-S2 bytes |
| --- | ---: | ---: | ---: | ---: |
| 896 | +4.672 | -1.048 | +.952 | -13.73% |
| 1920 | +4.174 | -1.121 | +1.023 | -13.03% |

All 14 curves improved on all three metrics and q2 was at least 0.6%
larger than q1. But equal-q losses moved: 67308662 q1 is now identical
and q9 BA improved by .583, yet q8 worsened by 1.923. On 68178433 q40
the loss fell from 2.860 to .850 but q35 lost 1.721. Do not promote.
Next compare localized error around the worst pixels, not another q cutoff.

`confident` requires both alternating halves of the existing filter sample
to prefer lower SSE plus gradient loss, without crossing the high-edge-
variance thresholds at levels 15 or 40. All tested sizes were byte-count
matched. On eight confirmation originals, median paired S2 was +.053 at
896 and unchanged at 1920; no integrated BA loss exceeded .05. At 896
the worst individual BA loss on 11301841 fell from .336 to .264 (q50);
146881886 still lost .182 at q75. The smaller benefit does not justify
changing the default at q25 and above.

| 896, q25/50/75/90 | Set | S2 | BA | PSNR dB | BA losses >.05 |
| --- | --- | ---: | ---: | ---: | ---: |
| `low-band` | 11 prior R30 misses | +.057 | +.089 | -.010 | 6 |
| `low-band` | 8 confirmation | -.046 | +.093 | -.019 | 4 |
| `chroma-target` | 11 prior R30 misses | .000 | -.022 | +.131 | 1 |
| `chroma-target` | 8 confirmation | -.030 | +.029 | +.094 | 4 |

`low-band` retains the adaptive 60/65 low-band threshold but fixes upper
diagonals at 70. Removing extra high-frequency suppression alone therefore
does not explain or fix the BA misses. `chroma-target` keeps the original
UV planes and builds a one-pass corrected target (minimum delta 2) on
non-neutral images. For each predictor it tests actual segment-quantized
4x4 coefficients after DC refinement. Require lower target SSE and lower
combined original + target SSE before normal UV mode rate scoring. This
does not compare two complete token streams. PSNR improved more reliably
than perceptual quality.

Rotated warm q25/75 runs at 896 vs the old default, median wall / cycles /
peak working set ratios: directional-balanced on the eight switched photos
.778/.773/1.001 (three repeats); on eight confirmation photos confident
1.001/1.006/1.000, low-band 1.051/1.052/1.000 and chroma-target
1.070/1.066/1.021 (five repeats). Unflagged across both sets:
1.020/1.012/1.000; no speedup claimed for unchanged paths.

**R34 spatial follow-up (`directional-edges`, opt-in).** On the balanced
grid above, 14 equal-q BA regressions exceeded +.35. Three had *lower*
mean distance in the peak macroblock despite the higher peak. On 67308662
at q8 the peak moved from (248,584) to (336,449), at a block boundary.
The new trial uses the balanced routing and lambda but assigns finer
quantization to blocks with chroma detail >=8 or both gradient >=4 and
mean luma >=64. For strength s = floor(base qindex / 12), use -s there
and +floor(s/3) elsewhere, subject to existing strength bounds. No new
bitstream syntax or runtime metric dependency.

Windows ARM64 -O3 `d346dd557871`, eight originals, 14 distinct sizes.
All 150 default outputs matched archived hashes. Excluding q1 bypasses,
136 equal-q comparisons gave:

| Trial | BA >+.35 | BA >+.05 | Median bytes vs default |
| --- | ---: | ---: | ---: |
| Balanced | 14 | 24 | -4.3% |
| Edge -8, background 0 | 1 | 3 | +11.5% |
| Tapered, strength capped at 4 | 3 | 9 | +1.0% |
| Selective `directional-edges` | 1 | 5 | +2.6% |

The selective trial improved all three matched-byte curve metrics on all
14 pairs. Median S2 / BA / PSNR dB / bytes at matched S2: 896
+3.237 / -.741 / +.891 / -9.79%; 1920 +2.657 / -1.089 / +.928 / -9.04%.
Equal-q growth reached 18%. Three rotated warm repeats at 896 q25/75 vs
the previous default: median wall / cycles / peak working set ratios
.827/.808/1.001 on eight switched scenes, 1.004/1.004/1.001 on eleven
unchanged controls. Commons smoke and dwebp parity passed.

Additional grid on the **same** originals, omitting points already used:
896 q0/3/6/8/12/17/23/30/45/55/65/80/85/95/99/100 and 1920
q0/6/17/35/65/85/95/100. All 14 q0 controls matched. Of 156 remaining
pairs three lost >.05 BA. On 120022105 at 1920 q6, BA rose from 8.555
to 10.799 (balanced 7.917), despite a lower global 3-norm and 3.9% more
bytes. The peak at (861,778) is already in a protected block. Do not
promote based on curve averages alone. See [spatial reproduction](quality.md#r27-r40-reproduction).

**R34 localized RDO (`directional-peak`, opt-in).** Start from
`directional-edges`. In protected macroblocks with chroma detail >=8,
add 4 times the squared excess of the worst absolute luma error over
12 per reconstructed 4x4, both for I16 and B_PRED. Retain the two best
B_PRED predictors. For each with excess error, retry the strongest
discarded AC at magnitude one if it reaches a third of the signaled step.
Refine DC and require both a smaller peak and lower distortion plus
estimated token cost. Commit the winner before predicting its neighbours.
This is a local proxy, not Butteraugli in the encoder.

At 120022105 1920 q6, MB 3797, default/balanced/edges all used B_PRED,
UV DC and V DCs 0,0,1,1. The luma predictor immediately left of the
peak was DC/LD/TM respectively. Disabling filtering reduced edges BA
from 10.799 to 9.782, still above default 8.555. A chroma-only retry
gave 10.803; the final luma trial gave 9.327 (25,734 vs 25,154 bytes
for edges). A stricter luma activity gate gave 9.245 but increased the
number of severe regressions elsewhere.

Windows ARM64 -O3 `94ed99876178`. Union of the two grids above; medians
of matched-byte curves vs default. Last columns count equal-q losses
vs default, excluding q0/1 bypasses. Fresh results exclude eight
byte-identical controls; four of five switched scenes depict Saturn.

| Set / trial | S2 | BA | PSNR dB | Matched-S2 bytes | BA >+.05 | BA >+.35 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 14 sizes / edges | +2.452 | -.783 | +.854 | -8.25% | 8/292 | 2/292 |
| 14 sizes / peak | +2.015 | -.751 | +.837 | -7.81% | 16/292 | 4/292 |
| 5 fresh / edges | +5.264 | -.698 | +1.695 | -16.76% | 13/40 | 4/40 |
| 5 fresh / peak | +5.181 | -.627 | +1.687 | -16.80% | 14/40 | 4/40 |

Four rotated warm repeats at 896 q25/75 on eight switched originals vs
prior default: wall/cycles/peak working set .784/.773/1.001 for edges,
.804/.795/1.001 for peak, 1.022/1.014/1.000 for unflagged. Final build
replayed all 1,272 hashes including archived controls; Commons smoke
and dwebp parity passed. No promotion: the local fix reduces the worst
loss but does not improve overall on edges. Inspect post-filter RGB and
neighbour propagation before increasing the penalty.

**R34 boundary and display trials (opt-in).** All three start from
`directional-edges`, not `directional-peak`, and only change search in
the finer segment. `directional-pair` compares the two best left predictors
when their costs differ by at most one lambda. It predicts the right
4x4 again for each reconstructed left edge, including its mode and token
context. The right block is searched normally after committing the left.
`directional-tight` uses the same two candidates but only searches the
neighbour when the cost gap is at most floor(lambda / 4).
`directional-rgb` rescores the best I16 vs B_PRED using reconstructed UV
and RGB error against the input, retaining the dry-run rate. The score
uses RGB SSE / 4 to approximate the scale of studio-range luma SSE.
`directional-boundary` combines both and also rescores the 8x4 pairs in RGB.

Display scoring filters scratch pixels only; intra prediction still sees
unfiltered neighbours. The proxy applies normal vertical then horizontal
internal edges, using the fixed qindex level before frame auto selection
(zero if disabled, capped for soft). Chroma is filtered per 8x8 plane and
upsampled with the decoder routine. Tile edges replicate chroma; external
macroblock filtering and subsequent row interactions are not simulated.
Partial macroblocks retain luma scoring. Final metrics use decoded files,
not the proxy.

Windows ARM64 -O3 `b42ab442e7fb`. Pooled 14 prior image sizes as above;
19 additional terrestrial Commons originals at 896, ten switched. Nine
controls stayed byte-identical at all eight settings. Medians vs default
on switched images, matched-byte scores and matched-S2 rate. Last columns
are **equal-q** BA regressions, excluding q0/1 bypasses.

| Set / trial | S2 | BA | PSNR dB | Matched-S2 bytes | BA >+.05 | BA >+.35 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Prior / edges | +2.452 | -.783 | +.854 | -8.25% | 8/292 | 2/292 |
| Prior / pair | +2.476 | -.737 | +.874 | -8.86% | 14/292 | 4/292 |
| Prior / rgb | +2.439 | -.767 | +.856 | -8.34% | 11/292 | 3/292 |
| Prior / boundary | +2.468 | -.716 | +.889 | -8.68% | 15/292 | 8/292 |
| Terrestrial / edges | +3.578 | -.614 | +.999 | -12.54% | 13/80 | 4/80 |
| Terrestrial / pair | +3.649 | -.648 | +1.011 | -12.64% | 7/80 | 2/80 |
| Terrestrial / rgb | +3.541 | -.595 | +.999 | -12.51% | 10/80 | 4/80 |
| Terrestrial / boundary | +3.610 | -.556 | +1.024 | -12.45% | 10/80 | 5/80 |

Pair improved all three curve metrics on all 24 switched image sizes,
but the street lamps q25 BA loss reached +2.131 at 11.2% fewer bytes.
At 120022105 1920 q6, BA was 8.555 default, 10.799 edges, 10.727 pair,
10.794 rgb and 10.424 boundary. No promotion. Check matched-size crops
and the final frame filter before spending more time on local RGB SSE.

Six rotated warm repeats at q25/75, 896, median wall ratios vs previous
unflagged `94ed99876178` (eight prior / ten new originals): edges
.804/.793, pair .891/.845, rgb .851/.807, boundary .910/.852. Unflagged
bytes matched but wall was 1.034/1.031 and cycles 1.039/1.039. Peak working
set ratios stayed within .2% of baseline. Recover this overhead before
release. Replayed 2,360 hashes including archived controls; Commons smoke,
dwebp parity and benchmark tests passed. Wasm and Linux x86-64 linked
but were not run. See [reproduction](quality.md#r27-r40-reproduction).

#### R34 follow-up: actual files and selective prediction

The default ARM64 NEON path now checks all 15 AC magnitudes together
before scalar deadzone quantization. Equality still takes the scalar path;
DC, reconstruction steps and predictor state are unchanged. All 2,360
archived output hashes matched. Chroma reconstruction is needed for
subsequent prediction even when RGB scoring is off.

Windows ARM64 -O3 `d4aa1f9d6503`, q25/75 at 896. Six rotated warm
repetitions of unflagged builds on eight prior / ten terrestrial switched
photos: previous wall vs pre-trial 1.035/1.038, new .964/.980, new cycles
.970/.971, peak working set 1.000/1.000. An earlier mixed-policy run
gave 1.092/.987 for new wall vs pre-trial, so timings are noisy. Separate
lowkey + confirm exact test (128 pairs) gave .986 wall and .981 cycles.

Five warm repeats: tight vs pair wall .944/.947. Tight improved integrated
matched-size S2 and BA on all 24 image sizes (median S2 +2.455/+3.682,
BA -.741/-.704). Equal-q BA losses above +.35 remained 4/292 and 2/80;
1920 q6 worsened to +2.591. Keep selective prediction opt-in.

For the 21 pair losses above +.05, bracket the default byte count using
actual files, not interpolated curves. BA deltas vs the original default:

| Scene / edge / q | Cap | Pair q / bytes | BA delta | Under-cap q / BA delta |
| --- | ---: | ---: | ---: | ---: |
| Lisbon / 896 / 25 | 3668 | 37 / 3646 | -.920 | 37 / -.920 |
| 120022105 / 1920 / 6 | 24200 | 5 / 24290 | -.014 | 4 / -.378 |
| Flower1167 / 896 / 6 | 7734 | 7 / 7820 | -.080 | 6 / +.643 |
| 68178433 / 896 / 40 | 11150 | 40 / 11072 | +.709 | 40 / +.709 |

Only 13/21 nearest pair files were within 1%. Six nearest and eight
under-cap files lost more than .35 BA; tight had five and five on this
pair-selected subset. At 68178433 the peak at (449,112) worsened despite
the containing block improving by .101 on average. At q25 pair size
ratios ranged from .888 to 1.102 across terrestrial photos. Nearest pair
qindex shifts across the 21 ranged from -10 to +4 (six negative, seven
zero, eight positive). No uniform photographic offset or default change
to the quality table is supported.

#### R34: Freesia hotspot diagnosis

On Commons 68178433 (Freesia, 647x896, q40), the pair peak at
(449,112) is downstream of a horizontal lookahead decision. At (440,104)
(MB 273, block 10), B_HD beats B_DC alone (173 vs 213), but loses
including the right neighbour (365 vs 299; lambda 462). The right block
reconstructs identically. The left block differs by at most two luma
levels, which propagate through prediction into MB 315 block 0.
Both paths choose B_RD and DC -1. The first vertical AC (array index 4)
is 32 with pair search and 34 without that one decision. The zero-bin
threshold is 70% of 46 = 32.2, so the transmitted AC changes from 0 to +1.

| q40 encode | Bytes | Butteraugli | S2 |
| --- | ---: | ---: | ---: |
| Default | 11150 | 5.009 | 64.734 |
| Directional edges | 11096 | 4.886 | 68.535 |
| Directional pair | 11072 | 5.717 | 68.457 |
| Pair except MB 273 block 10 | 11080 | 4.879 | 68.451 |
| Pair retaining only that extra AC in MB 315 | 11078 | 4.891 | 68.463 |

Last two rows are diagnostic interventions, not CLI options. Set beam
width to one only for the indicated left block, or independently set
the selected coefficient to +1 before committing the block, rerun DC
refinement and update distortion. Continue normal raster encoding and
auto filtering. All three pair runs selected level 15 and had identical
unfiltered chroma. Disabling lookahead throughout MB 315 alone gave
5.707 at level 15. Full-frame streaming RGB matched dwebp.

For all four severe pair losses within 1% of target, override only the
final filter level before assembly. Verify identical `dwebp -nofilter
-yuv` samples within each sweep; score normally decoded full frames.
Numbers below are BA, not differences. Best of five is diagnostic only.

| Scene / edge / default q to pair q | Default | Pair auto | Pair off | Best pair (level) |
| --- | ---: | ---: | ---: | ---: |
| 68178433 / 896 / 40 to 40 | 5.009 | 5.717 | 5.674 | 5.616 (30) |
| 68178433 / 896 / 20 to 19 | 5.812 | 6.597 | 6.546 | 6.347 (24) |
| 68178433 / 1920 / 17 to 17 | 6.709 | 7.127 | 7.530 | 6.992 (52) |
| 67302561 / 896 / 75 to 73 | 2.763 | 3.134 | 2.813 | 2.813 (0) |

At q19, lowering level 48 to 24 reduces the map at (120,475) from
6.597 to 3.566 but exposes another peak at (447,109). At q17 both
edges and pair use level 26, yet edges scores 5.783. The q17 peak
is in the coarser segment where pair search is already off. A local
lookahead veto or global filter cap is not sufficient. Test explicit
zero versus unit low-frequency AC choices near the deadzone, charging
token cost and checking downstream reconstruction, not a global retune.

#### R37: selective low-frequency retention

`--photo-trial directional-retain` builds on `directional-pair`. After
choosing a predictor, retry the first horizontal or vertical AC only at
the top-left 4x4 of a finer-segment macroblock with both neighbours.
Require B_RD, B_VR, B_HD or B_TM and a nonzero DC with no surviving AC.
Only the integer immediately below the deadzone qualifies (32 for step
46 at 70%). Compare each signed unit separately against zero, refining
DC and charging estimated token bits. Require lower ordinary SSE and
lower rate plus boundary-weighted SSE. The latter weights the right
column and bottom row feeding future predictors; it is not a simulation
of subsequent decisions. Commit before reconstructing later blocks.

Windows ARM64 -O3 `1fb51c2736e4`. The rule reproduced the Freesia q40
diagnostic result (11078 bytes, BA 4.891, S2 68.463) without scene
identifiers or coordinates. On the same 292 prior and 80 terrestrial
switched settings, severe equal-q BA losses vs default were:

| Search | Prior | Terrestrial |
| --- | ---: | ---: |
| Pair | 4 | 2 |
| Retry 65-70% in all protected blocks | 5 | 2 |
| Retry 65-70% at junctions | 5 | 4 |
| Last integer, mixed-edge junctions | 4 | 3 |
| Same, nonzero DC only and no AC | 3 | 2 |

The final rule changed 82/292 and 11/80 files vs pair. Median incremental
matched-size S2 and BA changes were below .001 in magnitude. Of the 21
original regression brackets, 13 matched within 1% of target; three
had severe BA losses instead of four. Four warm rotated runs at q25/75
on 18 photos gave median wall/cycle ratios .985/.988 vs pair, peak
working set 1.000; treat this as roughly cost-neutral. Replayed 944
default/pair hashes and 100 inactive controls exactly.

Keep opt-in. At 67308662 q20, BA rose from 5.714 to 6.684 vs pair
(still .404 better than default). Both used filter level 24. With
filtering disabled, BA was 5.717 for both; investigate the new filtered
peak at (334,411) before considering promotion.

**R39 `fitted-pair`.** Fit R30 vs R38 at 896 (28 training, six validation).
Choose close-pair for integer mean block activity <=39, adaptive-band
otherwise. All 136 C outputs matched the selected hashes. Validation mean
S2 regret .040 vs .049 always adaptive-band and .103 always close-pair;
worst .129 tied adaptive-band. Wall ratio 1.086. Too little gain to promote.

**R40 `--max-effort`** (offline budget driver only). At .35/.65/1.2 bpp
on Church, Elbrus and Swift at 896, all nine outputs met the cap and
replayed exactly; a one-byte cap failed without output. Median utilization
98.64%, 84-98 attempts, median 25.48 s including scoring under concurrent
validation load, median peak encoder working set 13,582,336 bytes. Against
R26 highest feasible q, median +1.410 S2 (9/9); against the same search
with `perceptual`, eight ties and +.107 on Elbrus .65 via adaptive-band.
Against cwebp 1.6.0 `-m 6 -sharp_yuv -af -pass 10 -size CAP`, all nine
reference files fit; four wins, median -.235 S2. These are fixed caps,
not identical sizes. More retries alone did not solve Swift.

## R27-R29 deblocking and resolution

**Research only, defaults unchanged.** Use `--photo-trial gradient` to add
squared gradient magnitude loss across the seven adjacent pixel pairs of
each sampled edge to pixel SSE. `stable` retains ordinary SSE but prefers
the lowest positive level within the existing 0.3% margin of the minimum
when that would reduce the selected level. It never turns filtering off on
a tie. `gradient-stable` combines both. Explicit loopfilter options bypass
these trials, including `--loopfilter-auto`. Sampling, candidate levels,
sharpness and coefficient decisions are unchanged.

Windows ARM64 Clang -O3, base `d18bca2` (encoder SHA-256 prefix
`571266d015de`), trial `9369b85b0a71`. All six Commons splits (49 originals,
all development data), q25/50/75/90. Sizes are maximum long edges without
upscaling. Medians versus unflagged at matched bytes; last column is
percentage change in bytes at matched SSIMULACRA2 (S2). Filter-only trials
use paired log-byte integration without discarding dominated points for
score differences, since each pair had identical file size. Matched-score
rates and the perceptual preset use the benchmark's overlapping frontiers.

| Trial | Edge | S2 | Butteraugli | RGB PSNR dB | S2 wins | Bytes % |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| gradient | 896 | +.153 | .000 | .000 | 38/49 | -.64 |
| stable | 320 | +.124 | -.001 | +.003 | 42/49 | -.53 |
| stable | 896 | +.154 | .000 | +.0005 | 42/49 | -.64 |
| stable | 1920 | +.161 | -.008 | .000 | 41/49 | -.80 |
| gradient-stable | 896 | +.387 | -.005 | -.005 | 47/49 | -1.84 |
| perceptual | 320 | +1.139 | -.110 | +.218 | 49/49 | -4.75 |
| perceptual | 896 | +.829 | -.117 | +.119 | 48/49 | -3.37 |
| perceptual | 1920 | +.685 | -.121 | +.031 | 46/49 | -3.15 |

At 896, gradient alone exceeded +.05 Butteraugli on four scenes. The
combination also missed on four and lost over .05 dB on three. Stable
changed 101/196 levels at 896, with no S2 losses there. Across all three
sizes stable had three Butteraugli misses and no S2 or PSNR limit misses.
Rechecking q25..90 step 5 cleared 97364279 at 320 (-.049) and 146881886
at 896 (-.015). **Emerald Swift at 320 still lost +.071** (q75: +.343).
Discarding dominated points would report only +.025 on this dense grid.
At Kent 896, stable kept q25 level 14 and reduced the sum of absolute
adjacent level changes from 21 to 12. Restricting stable to the automatic
photo branch would avoid Swift but also skip all 49 small inputs. Test on
independent originals before considering that restriction.

R29: using identical scenes rather than different subsets, perceptual
still loses some advantage at larger sizes (median within-scene 1920
minus 320 gain: -.615 S2, -.155 dB). At 1920 seven PSNR losses exceeded
.05 dB: 16616059, 74373660, 157329464, 31163870, 71367270, 115821086,
146881886. At 320 twelve BA losses exceeded .05 on the coarse grid.
Recheck densely before fitting a scale rule. All 320 inputs used fallback
search versus 43/49 on the photo branch at each larger size; isolate this
switch before attributing differences to spatial frequency.

Each scored file passed dwebp RGB parity. The unflagged build reproduced
292 saved-build encodes (all 896 plus evaluation, fog and holdout at both
other sizes), plus 72 endpoint/override comparisons. Commons smoke passed.
At 896 on evaluation and validation, warmup then four rotated repetitions
per q, stable/base median wall ratio 1.014 (IQR .954-1.067), peak working
set 1.000; unflagged/base 1.013 wall. No reliable speed difference. Native
Linux, fresh holdout, visual review, sharpness and finer candidates remain open.

Reproduce the quality grid with the benchmark tools on PATH (set the two
metric executable paths). Repeat for `tuning`, `training`, `validation`,
`holdout` and `fog` with separate output directories. Gradient variants
only need the 896 grid for the table. For dense checks use `--scene` and
`--q 25 30 35 40 45 50 55 60 65 70 75 80 85 90`. For paired scores use
`curve_difference` on the two sorted `(log(bytes), score)` series from
`samples.csv` directly, after verifying identical sizes at each q.

```sh
python scripts/benchmark_encoder.py --encoder build/encoder --decoder build/decoder \
  --split evaluation --edges 320 896 1920 --q 25 50 75 90 --timeout 60 --runs 1 \
  --variant 'gradient=--photo-trial gradient' --variant 'stable=--photo-trial stable' \
  --variant 'gradient-stable=--photo-trial gradient-stable' \
  --variant 'perceptual=--photo-trial perceptual' --profile \
  --ssimulacra2 "$S2" --butteraugli "$BA" --out-dir build/r27-evaluation
```

## Perceptual photo preset

**Opt in with `--photo-trial perceptual`.** The ordinary encoder has not
changed its policy. This follow-up to R15/R17/R20/R21 combines:

- A luma AC zero threshold of 60%, 70% or 80% of the signaled step for
  transform coordinates `u+v <= 2`, `= 3` or `>= 4`, respectively. Apply
  to both B_PRED and I16, leaving DC, Y2 and inverse quantization alone.
- R20 local luma lambda and one R21 chroma correction iteration.
- Automatic deblocking capped at the rounded two-thirds fixed level unless
  RMS chroma deviation from 128 is at most three levels, measured over both
  source chroma planes. These near-neutral scenes retain normal automatic
  filtering. Explicit filter options always take priority.
- Exact signal ordering, duplicate predictor rejection and I16 termination
  when rate plus accumulated pixel error cannot beat the earlier winner.

**Why filtering matters.** Kent q25 used level 14 by default but level 21
after changing any of frequency scoring, local lambda or chroma. The
apparent R15 S2 loss was 1.447. At fixed level 21 it was a gain of .022
(42.499 to 42.521). The R20 difference narrowed from -1.765 to -.296.
The filter decision amplified these changes rather than explaining all of
them. On the three evaluation and three development fog photos, holding
deblocking levels equal, quadrupling the R15 distortion penalty (`strong`)
averaged +.077 S2; moving the weighting into quantization (`spectral`)
averaged +.405 S2 and -.137 Butteraugli, improving both on all six.

On the 28 training and three tuning photos at 896, `spectral` with the
soft cap yielded median +.609 S2 versus unflagged, `spectral-local` +.641
and `spectral-chroma` +.728. Local allocation alone did not consistently
help. Chroma reduced the number of PSNR losses greater than .05 dB from
13 to five. Four were monochrome; the fifth had mean squared chroma
deviation 4.34. Retaining automatic deblocking for this group reduced
the five losses to one. This guard was derived from development scores.

**Final results.** Windows ARM64 Clang -O3, baseline `115b165` (executable
SHA-256 prefix `468c8cec3a49`), guarded build `d5c0b72c1ece`. Quality
25/50/75/90; medians of per-scene differences over shared log-byte
intervals. Bytes column instead compares rates at matched SSIMULACRA2.
All 240 preset files matched the corresponding dwebp-checked measurement
hashes, including the five retained-filter cases. Unflagged and `exact`
outputs matched the saved baseline at all 240 points.

| Long edge and originals | S2 | Butteraugli | RGB PSNR | Bytes | S2 wins |
| --- | ---: | ---: | ---: | ---: | ---: |
| 320 validation | +1.197 | -.116 | +.243 dB | -5.02% | 6/6 |
| 896 all splits | +.829 | -.117 | +.119 dB | -3.37% | 48/49 |
| 1920 previous holdout | +.318 | -.029 | -.018 dB | -1.52% | 5/5 |

At the same numeric q, median 896 file growth was +3.80%, +3.75%,
+2.36%, +1.87% respectively (worst +10.60% on the galaxy pair at q90).
The nine R26 evaluation caps all fit with median 98.15% utilization and
+1.41 S2 versus the earlier measured feasible winners; all nine improved.
Warm timing on the six validation and three evaluation photos at 896,
four rotated repeats at each q, gave a median paired wall ratio of
1.047 (IQR .937-1.137), cycles 1.054 and peak working set 1.002.
`exact` alone gave .976 wall (IQR .893-1.034), insufficient to claim
a reliable speedup. Linux x86-64 cross-linked, not run natively.

**Why not default.** The preselected per-image regression limits were
.5 S2, .05 Butteraugli and .05 dB PSNR. Six of 49 exceeded the BA
limit at 896 and one missed PSNR (71367270, -.097 dB). Rechecking the
six BA misses with 10 or 14 points left 164986520 at +.094; the other
five no longer missed. At 1920 the denser grid still had 42025729 at
+.152 BA and 115821086 at -.071 dB PSNR. The previously unseen Tuntorp
scene scored +1.520 S2, -.066 BA and -.036 dB PSNR at 896; it is no
longer unseen. Additional independent scenes and visual review are needed.
See [reproduction](quality.md#photography-trials).

## R14-R26 photography trials

**Defaults unchanged.** `--photo-trial NAME` runs one experiment on top of
automatic `bpred-rdo`, not the legacy tuning defaults. Do not combine it
with manual tuning, another trial or `--rdo-trace`. `off` is the control.
`--profile` reports `photo_policy` (1 for the photo branch, 0 otherwise).
Search and conversion trials also run on fallback images; `three`, `four`,
`none`, `lambda6` and `lambda8` change only the photo branch.

Windows ARM64, freestanding Clang -O3. SHA-256 prefixes: baseline
`f6eeaaf860a0`, initial trials `daa55f41c69d`, trace and budget trials
`aef4dbcb2179`, fog `dbb905cd04e8`, edit counters `ee307659cf83`,
ordered search `468c8cec3a49`. The evaluation sweep covered Church,
Elbrus and Emerald Swift, 896 long edge, q25/50/75/90. Three new
[fog scenes](images/README.md#research-splits) used the same grid.
Scores below are differences integrated over common log-byte intervals,
not equal-q comparisons. Positive SSIMULACRA2 (S2) and negative Butteraugli
(BA) are improvements. One timed run plus a separate profile per point
is **screening**, not evidence of a small speedup. The benchmark checked
every decoded RGB byte against dwebp. The final ordered-search build
reproduced 546 native sample hashes across evaluation, training,
validation, fog and the historical exceptions, plus 30 fitted decisions.

| Trial | What changed and what happened |
| --- | --- |
| R14 `features` | Visible 16x16 statistics to stderr CSV. On Ella Valley q65, 2,128 blocks, Pearson correlation with decoded RGB MSE: gradient .947, prediction residual .930, mixed difference .923, variance .839, chroma .708, mean -.341, directional imbalance -.163. This is one scene, not noise classification. |
| R15 `frequency`, `magnitude`, `haar` | Add band-weighted transform error of clipped reconstruction, transform magnitude error or Haar detail loss to SSE. Reconstructed I16 includes Y2. Median paired analysis ratios 1.10, 1.14, 1.13. Frequency S2 changes +.068/-.010/-.001; magnitude and Haar did not consistently improve both scores. |
| R16 `masked` | Activity, direction and chroma modulate the band penalty. Church BA +.134, median analysis +11%. No visual approval. |
| R17 `ordered`, `duplicate` | Sort modes by neighbor-dependent signal cost and preserve original ties, or reject identical predictors with no cheaper signal. See exact trials below. |
| R18 `trellis`, `sparse`, `i16`, `uv`, `joint`, `y2` | Guarded I4 AC, sparse I4, I16 AC, UV AC, joint I4 DC/AC and I16 Walsh trials respectively. Existing EOB search retained. Evaluation analysis +43%, +19%, +17%, +16% for the first four. On fog, joint +37% with S2 -.270/-.015/-.052; Y2 +14% with S2 -.939/-2.439/-1.267. Per-plane calibration remains open. |
| R19 `three`, `four`, `none` | Compact unused or identical classes and signal the complete VP8 probability tree. Three/four lost .295/.282 S2 on Swift; no segmentation lost 1.464. Four lost .153 to .385 on all fog scenes. |
| R20 `local`, `local-only` | Bounded luma lambda (224..287)/256 with or without segmentation. With segmentation BA improved on all three fog scenes, but S2 fell .276 on Kent. Without segmentation S2 fell 1.349 on Swift. |
| R21 `sharp`, `chroma1`, `chroma2` | Decoder RGB feedback, at most six chroma levels per iteration, accept only lower whole-image RGB SSE. Scratch: 3*width*height + 2*ceil(width/2)*ceil(height/2) bytes reused. Median conversion 1.75 ms baseline, 2.09 sharp, 5.37/7.14 iterative. Swift conversion MSE 16.91 -> 13.75 -> 12.25, but final BA +.019/+.114. |
| R22 `guard`, `force`, manual `--rdo-legacy` | Dark residual guard changed no selection on the tested evaluation, fog and three historical training exceptions. Forcing photos on Elbrus gave +.442 S2 but +.120 BA. Forcing on 177573105 and 3603786 gave BA -.762 and +.216. One chroma iteration improved BA on all three training exceptions but hurt all three evaluation and fog scenes. Retain fallback. |
| R23 `expand` | Stop after four modes when cost <= lambda, entropy signaling only. Exhaustive traces verified C decisions: 319 misses / 26,880 training blocks, 49 / 6,784 validation, worst validation regret 353 cost units. Median analysis savings 3.2% evaluation, .7% fog, below 10%; fog S2 fell on all three. |
| R24 `edit` | After guarded I4 trellis, try dropping a high-band unit coefficient with a boundary guard and masked RD test. Only 25 accepted / 14,752 sampled trials, 62.6 us per acceptance including rejected probes, not necessarily emitted blocks. Evaluation analysis +51%, Church BA +.144. |
| R25 `distilled` | Fit a one-split tree to edit vs trellis matched-size S2 curves, q35/65/85, first five lexicographic 896px originals each in training and validation. Edit if integer mean of block means <=82. All 30 C outputs matched the selected hashes. Mean validation S2 regret .177 (worst .576), vs .046 for editing above mean 63 and .131 for always trellis. Zero training regret did not generalize. |
| R26 `lambda6`, `lambda8`, offline budget search | At .65 bpp Swift S2 43.14 baseline, 42.36/43.41 for lambda 6/8, 43.66 local, 41.93 four classes. No universal winner. |

**Exact trials.** Six tuning/evaluation photos at 896, q0/25/75/100,
one warmup then five rotated runs (120 pairs). Both variants and unflagged
build matched the original bytes. Relative to the same build unflagged,
ordered median wall ratio .985 (IQR .934-1.016), duplicate .994
(.931-1.031); both median peak working set ratios 1.000. On 37 evaluation,
training and validation scenes at q75, the same bytes required 63,553
sampled candidate evaluations normally, 62,146 ordered or 62,082 duplicate.
Timing variability and missing native Linux measurements preclude promotion.
Linux x86-64 cross-linked with Clang allowing the pre-existing unused
predictor warning. Windows smoke passed 36 decoder fixtures, nine round
trips, segment ID/qindex, option, partition, determinism and cap checks.

**Budget search.** [encode_budget.py](scripts/encode_budget.py) tests up to
14 complete encodes, keeps highest feasible numeric q, probes around
observed sizes without assuming monotonicity and checks actual RIFF length.
It is not a perceptual oracle. A first pass missed Swift q1 by treating
q0 like an ordinary endpoint (32.58 S2 loss); q1 is now explicitly checked
before settling for q0. On the three evaluation scenes at .35/.65/1.2 bpp,
all nine outputs matched the best feasible S2 on the measured grid
(probes plus five-point quality steps and q1-4), not necessarily all 101
qualities. Median utilization 98.22%, minimum 88.49%, 12-14 attempts,
median 2.28 s including process launches, maximum child working set
15,880,192 bytes. A one-byte cap returned nonzero without writing output.

See [reproduction commands](quality.md#photography-trials).

## Automatic photo search

2026-12-17, Windows ARM64, same toolchain as below. **Promoted for a
subset of inputs.** Against revision `4073a89` (`1906eb38c268`), the new
unflagged `bpred-rdo` uses one pass with adaptive packing, fractional costs,
entropy signaling, lambda multiplier 7 and UV AC selection scale 100 when
quality is positive, area is at least 512 squared and mean Y is at least
64 on the encoder's limited-range plane. No scene IDs enter the decision.
`--rdo-legacy` pins the previous two-pass settings. Manual tuning also
starts there. These are CLI choices, not changes to VP8 decoding.

**Cause and mitigation.** The earlier `lighter` experiment still biased
UV AC coefficient selection to 130% of the signaled step. At 896, removing
segmentation alone improved Butteraugli on three outliers, but not enough
on the galaxy pair. Restoring normal chroma selection with fixed segmentation
gave the daylight scene -1.482 instead of +0.140, yet the galaxy pair still
lost 0.284. Reinstating the second pass alone helped Elbrus at 896 but
still lost 0.132 at 1920. Keep the original search for dark images rather
than relying on any one of these changes. Small images also retain it:
two 320px training images and the Baya Weaver still missed the Butteraugli
gate with normal chroma selection. Local runs: `loss-train`, `loss-elbrus`,
`loss-sky`, `loss-uv-{train,val,tune,small}` in `build/test-artifacts/`.

| Original 896 outlier | Earlier trial Butteraugli delta | New default delta |
|---|---:|---:|
| Dalian, commons-29390726 | +0.140 | -1.577 |
| commons-177573105 | +0.070 | 0 (same bytes) |
| Galaxy pair, commons-3603786 | +0.208 | 0 (same bytes) |
| Elbrus Milky Way | +0.160 | 0 (same bytes) |

Automatic chroma-aware segmentation uses a maximum symmetric delta of
`clamp(floor(qindex / 4) - 1, 0, 4)`, still limited by the available
quantizer range. Explicit segmentation retains the original maximum four.
At q95 the worst size ratio on six validation originals fell from 1.780
with a fixed delta to 1.034 (`loss-limits`, `photo-dense`).

**Results.** `photo-{training,tuning,evaluation,validation,holdout}` used
q25/50/75/90. All 62 scene/size comparisons had overlapping curves and
passed the existing per-image matched-size limits. Scores below are median
changes at matched bytes; bytes and elapsed time match SSIMULACRA2. Ratios
are inverted per image before taking medians because the benchmark labels
the candidate `ours` and the saved baseline `previous`.

| Grid | Bytes | SSIMULACRA2 | Butteraugli | RGB PSNR | Time ratio |
|---|---:|---:|---:|---:|---:|
| All 45 at 896 | -13.32% | +3.35 | -0.445 | +0.67 dB | not pooled |
| Validation 896 (6) | -16.43% | +3.53 | -0.242 | +0.77 dB | 0.722 |
| Previously used holdout 896 (5) | -13.21% | +3.47 | -0.535 | +0.67 dB | 0.678 |
| Previously used holdout 1920 (5) | -14.21% | +3.59 | -0.385 | +0.51 dB | 0.740 |

Validation and holdout used three timed runs; the other splits were
single-run quality checks. At 896, 39 scenes changed and six kept identical
bytes. Fourteen of 135 fixed budgets were unreachable. The gains are
curve averages, not guarantees at every q: e.g. at fixed q75 median bytes
fell 6.7%, but worst Butteraugli increased 0.56. At q90 the largest file
increase was 9.3%. The splits have been consulted previously and are not
an independent generalization claim. More small, dark and non-photo data
remain useful.

`photo-dense` and `photo-portrait` checked q10/25/40/50/60/70/75/80/85/90/95/100.
The Dalian case improved Butteraugli by 1.56 and 1.62 at 896 and 1920,
respectively. All six validation curves also passed. The final build
(`f6eeaaf860a0`) and `--rdo-legacy` reproduced all 496 local grid hashes
after the last CLI edits. Windows Commons smoke and the Linux x86-64
freestanding cross-link passed; native Linux performance remains untested.
See [reproduction instructions](quality.md#encoder-research-tools).

## Count-only search and entropy signaling

2026-12-17 follow-up to R04/R06-R09/R11-R13, same Windows ARM64 host
and tools as below. Starting revision `7d8f3e97`, encoder SHA-256 prefix
`f361af6b5090`; final `c166e57fb5c9` (the standard rebuild `1906eb38c268`
differs only in the PE timestamp). [Reproduction](quality.md#encoder-research-tools).
Local reports below are under `build/test-artifacts/`.

**Default: same bytes, less work.** Counting normalization shifts and the
outgoing arithmetic range replaces temporary writes in coefficient trials.
The counter and writer traverse the same token paths. The legacy flushed
cost counts the first byte after 24 shifts, then one per eight, plus four
finish bytes. Reuse clamped source blocks and winning reconstruction errors,
refreshing distortion after trellis changes. NEON now handles weighted
boundary error as well as ordinary SSE. The portable implementation remains.

- `next-count.csv`: six development scenes at 896, q25/65/90, five rotating
  runs. Reconstruction changes alone took 0.989 times baseline; adding the
  counter took 0.781. The small first gain overlaps timing noise.
- `next-default.csv`: six validation scenes at 896, q25/50/75/90, warmup
  then five paired runs. Final/default time ratio 0.828 (interquartile
  range 0.766-0.902), cycles 0.823, peak working set 14.77 vs 14.79 MB.
  Time ratios by ascending quality: 0.881/0.839/0.778/0.800. The executable
  shrank from 178,688 to 176,128 bytes. In separate validation profiles
  before the entropy cutoff, mean analysis fell from 150.4 to 114.3 ms;
  the two passes still cost 56.8 and 55.6 ms.
- All 48 validation and 40 larger-set default hashes matched the previous
  build. The 12,544 sampled training/validation trace rows matched the
  earlier exhaustive trace byte for byte. Another 180 three-way comparisons
  covered q0/35/100 and ten configurations including trellis, lookahead,
  partitioned replay and segmentation. The intentionally changed fractional
  entropy combination used the pre-counter build as its control. Windows
  Commons smoke and Linux x86-64 freestanding cross-link passed; no Linux
  runtime or hardware-counter result.

**Opt-in: single pass, fractional rates, entropy signaling, detail
segmentation and lambda multiplier 7** (`lighter` in the validation and
larger reports). This changes decisions. Previously I16 and UV mode costs
could round to a whole proxy unit even with fractional coefficient rates.
The entropy search now skips a candidate before transforming it if its
mode charge cannot beat the incumbent. In `next-bound.csv`, all 48 outputs
matched the unpruned policy and median paired elapsed time was 0.947 times
unpruned (144 pairs, interquartile range 0.894-1.038). In `next-audit`,
39.0% of training and 50.0% of validation modes met the bound. Pass-one
validation replay ranking losses were 1.65% vs 8.09% for default, but
the policies visit different states and have different mode charges.

`next-tuning` screened seven combinations. Entropy signaling plus detail at
lambda 10 saved 9.99% median bytes vs 1.53% for single/fractional alone.
The following results use q25/50/75/90, interpolated only over shared
intervals. Rate and time match SSIMULACRA2; scores match bytes.

| Set | Median bytes | SSIMULACRA2 | Worst Butteraugli change | Time ratio |
|---|---:|---:|---:|---:|
| Validation 320 (6) | -13.11% | +3.05 | +0.091 | 0.820 |
| Validation 896 (6) | -13.87% | +3.34 | -0.095 | 0.806 |
| Previously used holdout 896 (5) | -10.58% | +3.23 | -0.208 | 0.747 |
| Previously used holdout 1920 (5) | -12.47% | +3.69 | -0.010 | 0.742 |

`next-validation` predates the exact entropy cutoff; `next-large` includes
it. Both used three runs. Pooling their 896 rows with `next-training` (one
run), `next-chalk` and `next-evaluation` (two runs, quality only) covers all
45 originals once. All 45 improved SSIMULACRA2 at matched size (median
+3.17), and median rate fell 13.34%. All score intervals overlapped by at
least 17 points. Of 135 fixed budgets, 13 were unreachable on this grid.
With the trial as the direct comparator, method 4 used 2.41% more median
bytes at matched SSIMULACRA2, but gained 0.39 dB median PSNR at matched
size. This pooled set includes tuning data; it is not an independent test.

**Do not enable by size alone.** Four 896 scenes exceeded the +0.02
Butteraugli limit, including a daylight people scene and two astronomy
images. Elbrus also lost 0.048 dB PSNR. At 1920 Elbrus and Hong Kong
regressed on Butteraugli. A simple brightness cutoff would miss the
daylight case. New independent categories and targeted analysis of those
outliers are needed before selecting a default.

## R01-R13 native ARM64 experiments

2026-12-17, Windows ARM64, Snapdragon X1E80100, Clang 23.1.7 with LTO.
Baseline: `2070d09b2af7c7224fc75cf3de09c99424e38632`, rebuilt `-Os`,
SHA-256 prefix `59e80ddec800`. Frozen default: `f361af6b5090`, `-O3`.
Native MSYS2 libwebp 1.6.0, ImageMagick 7.1.2-38 Q16 and libjxl 0.13.0
metrics are test tools only. See [commands and definitions](quality.md#encoder-research-tools).
Local run names below are relative to `build/test-artifacts/`; the raw
reports and images are not checked in. All timing ratios are elapsed time,
not throughput. Short grids and small sets are screening experiments.

**Default decision:** keep the existing quality policy. Use the exact
mode bound, I16-first ordering, bounded dry-run scratch and ARM64 NEON
reconstruction SSE. Windows now builds the encoder with `-O3` by default;
`-EncoderOpt '-Os'` remains available. The speed build is larger (178,688
vs 88,064 bytes for the original). No new runtime library is needed.

### R01-R03: inputs, profiles and spatial comparisons

- R01: 39 new Commons originals supplement the six known scenes. Training,
  validation and final test have 28/6/5 originals. All 135 prepared RGB
  PNGs passed provenance hash and dimension checks. The download service
  returned HTTP 429 during collection. Stop at 45 originals for this run,
  not the proposed 100. Expand the limited validation/test categories and
  add maps, text, gradients, illustrations and difficult noise before generalizing.
- R02 (`r02`): 144 samples on the three original tuning scenes at 320 and
  896, q25/50/75/90, three timed runs. At 896 the median CLI ms/MP was
  458 for the old default, 124 for `bpred`, and 94/97/140/170 for native
  `cwebp -m 0/2/4/6`. These are equal numeric grids, not matched quality.
  Analysis was 84.3% of top-level profiled time (42.7% first pass, 40.9%
  second), PNG 12.2%, tokens 2.0%. Even free token packing would save
  only about 2%. Windows process cycles and peak working set were available;
  Linux native timing, instruction, cache and branch counters remain open.
- R03 (`r03-chalk`, `r03-sky`): at our q65, search all integer reference
  qualities. At 896, Chalks used B_PRED in 1,122 of 2,128 macroblocks vs
  1,735 for method 4, and 51,835 nonzero coefficients vs 43,356. RGB SSE
  was 76.38M vs 56.18M (35,080 vs 34,922 bytes). Elbrus also used less
  B_PRED (796 vs 1,555), but RGB SSE was **lower**, 84.13M vs 88.47M
  (52,286 vs 51,622 bytes). Both error directions repeated at 320.
  Mode frequency alone does not explain the gap. At both sizes, supplying
  our pre-compression I420 to `cwebp` reproduced its PNG result byte for
  byte, as did RGB BMP. Conversion-only PSNR at 896 was 36.22/36.06 dB
  (Chalks/Elbrus). Median reference CLI times for PNG/BMP/I420 were
  56/52/43 and 61/55/46 ms respectively; these include I/O and startup.

### R04-R05: what changes decisions

`r13-policy` used q25/50/75/90 at 320, 10,368 training and 2,176 validation
blocks. The replay check compares total arithmetic progress and outgoing
range against the real writer, including across partition boundaries. It
does not claim exact per-block byte attribution. On validation pass two,
estimated coefficient cost was biased high by 0.80 bits/candidate, with
0.82 bits mean absolute error. Replaying all candidates while retaining
the mode charge changed the best cost for 7.9% of sampled blocks (mean
regret 16.42 in local score units). By number of active coefficient
neighbors, the fractions were 0/16.1/10.2% for 0/1/2. These local
comparisons do not measure propagation into later predictions.

In `r-validation`, adaptive re-analysis changed luma modes in 4,709 of
61,552 macroblocks, UV modes in 6,488, and 414,812 coefficient levels
out of 24,620,800. Right/bottom luma edges changed on 248/492 sampled
macroblocks. The final probability table differed from the first-pass
estimate at 3,546 of 50,688 entries across 48 files. At 896, mean
instrumented pass times were 74.8 and 74.6 ms. The second pass is not
redundant even when relatively few levels change.

### R06-R11: decision and search trials

`r05-11` and `r-eval` used the original three scenes per split, 320,
q20/40/60/80, three runs. `r07-10` used tuning q25/50/75/90, two runs.
The following validation table uses six **new** scenes, both 320 and
896, q25/50/75/90, three runs (`r-validation`, 336 files). Each row
summarizes 12 per-image matched intervals vs the exact speed build.
Time and rate are matched on SSIMULACRA2; scores are at matched bytes.
Timing is indicative because some other experiments ran concurrently.

| Policy | Median time ratio | Median bytes | Median SSIMULACRA2 [min, max] | Worst Butteraugli increase | Median RGB PSNR |
|---|---:|---:|---:|---:|---:|
| Fractional | 1.051 | -1.54% | +0.393 [-0.110, +0.900] | +0.367 | +0.054 dB |
| Single pass | 0.711 | -0.53% | +0.123 [-0.231, +0.606] | +0.085 | +0.021 dB |
| Both | 0.688 | -1.81% | +0.514 [-0.194, +0.832] | +0.181 | +0.081 dB |
| Learned expansion | 1.004 | +0.26% | -0.058 [-0.451, +0.487] | +0.059 | -0.012 dB |
| `cwebp -m 4` | 0.511 | -13.59% | +3.115 [+1.368, +6.384] | +0.215 | +0.801 dB |

Screening limits were 0.1 SSIMULACRA2 loss, 0.02 Butteraugli increase
or 0.03 dB PSNR loss on any validation input. The combined policy is
worth trying for speed, but **none of the four trials cleared the gate**.

- R06: external contexts alone lost 0.13-0.16 SSIMULACRA2 on the original
  evaluation set. Fractional plus entropy signaling gained 0.20-1.83 on
  tuning only. Test that interaction on new data before promotion.
- R07: use mean signaled DC/AC steps for local I4 and UV decisions, with
  a common final macroblock scale. Fractional step-based trials at lambda
  multipliers 7/10/13 had median tuning gains of 0.11/0.20/0.14; all had
  losses. No new default. Separate I16/trellis calibration remains open.
- R08: I16 is evaluated first. The full-branch cutoff saved only 152
  subblocks in 3,520 two-pass evaluation macroblocks and did not reliably
  beat the exact mode bound. Keep `--rdo-early-i16` opt-in. With default
  proxy signaling, modes after DC cost at least one lambda and those after
  HE at least two. Stop on ties in natural order; never use rounded partial
  token costs as lower bounds on the final dry run.
- R09: a cheap proxy/shortlist first pass saved about 20% median CLI time
  on original evaluation but lost up to 0.12 points. Single-pass adaptive
  packing is distinct from fixed probabilities, which lost 0.90-3.43.
- R10: Haar texture weights 1/4/8 had mixed or negative effects. Weight
  four ranged from -0.055 to +0.037 on evaluation at about 6% extra time.
- R11: activity-weighted lambda without segment signaling ranged from
  -0.043 to +0.005 on evaluation. M11 signaling and chroma-aware allocation
  remain comparison arms. Test edge direction and prediction difficulty
  independently on a broader set before adding more segments.

### R12-R13: exact speedups and learned pruning

`r12.csv`: six known 896 scenes, q65, warmup and five rotating paired
runs. Median elapsed ratios to the initial default were 0.908 for scalar
with the exact changes, 0.860 for NEON, 0.883 with the extra I16 branch
cutoff and 0.791 for `-O3` with NEON. The latter used 0.794 times the
process cycles; maximum peak working set was 15.62 vs 15.55 MB. These
are combined variants, not additive speedups. The NEON kernel matched
scalar clipping and SSE on 100,000 blocks including signed extremes.
The exact changes matched the previous bytes on 216 comparisons including
q0/100, segmented, skip/partitioned, trellis, reuse and lookahead settings.

Final holdout (`r-holdout`, frozen default vs baseline and method 4):
five new originals at 320 and 896, q25/50/75/90, three runs. All 40
default WebPs matched the old SHA-256 hashes. Median matched-SSIMULACRA2
time ratio across ten curves was 0.778 vs the old encoder. Method 4
took 0.536 times the new encoder's time and used 11.21% fewer bytes at
matched score, or gained 3.02 points at matched size. All 120 samples
passed decoder parity. This set covers only wildlife, plants and people.

R13: permit an extra lambda after four modes only when qindex >= 12.
The offline fit minimizes evaluated candidates at <=0.1% aggregate local
regret on training. It selected three lambda units vs the exact two.
Validation averaged 3.17 trials, 0.101% relative regret, zero 99th percentile
and 560 maximum regret. C decisions matched the offline rule. The exact
rule missed no lower cost. The extra approximation did not translate into
reliable end-to-end gains (see validation above), so it stays opt-in.

## December 2026: match RDO reconstruction to the bitstream

The RDO quantizer scaling flags bias coefficient selection. The VP8 frame
still signals the ordinary quantizers, so distortion scoring and prediction
references must use those same quantizers for reconstruction. The old loop
also used the scaled steps for reconstruction, including the default 130%
chroma AC step. This change keeps the coefficient selection settings and
the frame signaling unchanged.

On Windows ARM64, we swept `-q 30, 50, 70, 85, 95` on the nine prepared
Commons PNGs (`320`, `896`, and `1920` long edges), with the loopfilter
disabled in both builds of our encoder. The reference was `cwebp` 1.6.0
at method 4; all output was decoded with the same `dwebp`.
We averaged the change in bytes at matched luma SSIM, interpolating log
file size over each pair of curves' overlapping quality range.

| Comparison | Mean change in bytes at matched SSIM |
|---|---:|
| Old encoder vs `cwebp` | +30.1% |
| Corrected encoder vs `cwebp` | +28.1% |
| Corrected encoder vs old encoder | -1.0% |

Most of the gain came from the `1920`-pixel pastel chalk image (-7.1%);
the other eight changes ranged from -1.8% to +0.13%. On the six `320`- and
`896`-pixel inputs, RGB PSNR improved by **1.18 dB on average at matched
file size** (all six improved). It still trailed `cwebp` by 1.19 dB on that
subset. These PSNR comparisons interpolate over common log-size intervals
without extrapolation. The two red/green gradient fixtures also improved
on Butteraugli without changing file size.

## December 2026: faster RDO and deblocking by default

The default `bpred-rdo` mode now enables the existing loopfilter mapping.
It only changes the frame header's filter signaling; use `--no-loopfilter`
to reproduce the previous unfiltered output. Other modes keep their old
defaults.

On the prepared Commons photos, both encodes of each input were measured
on the same Windows ARM64 machine, alternating their order and decoding
with libwebp 1.6.0. Compared with `--no-loopfilter`:

| Long edges | Quality sweep | Bytes at matched SSIM | RGB PSNR at matched bytes |
|---|---|---:|---:|
| 320, 896 | 30, 55, 75, 90, 95 | -10.8% | +0.06 dB |
| 1920 | 30, 65, 90 | -9.2% | +0.12 dB |

All nine inputs improved on matched-SSIM rate. The harbour photo lost
0.01–0.03 dB of RGB PSNR; the other two photos gained PSNR at each size.
Filtering changed encode times by less than 1% in aggregate on each size
group.

We kept the `dry-run` estimator as the default. On the six smaller
inputs, `entropy` was 3.6% faster, but required 0.3% more bytes at matched
SSIM and lost 0.014 dB at matched size. Instead, the encoder now avoids
recursive coefficient-tree searches and reuses the DC refinement residual.
With filtering held fixed on 27 paired encodes (all nine prepared inputs
at `-q 40, 75, 90`), the output was byte-identical and total encode time
fell from 117.2 s to 111.6 s, about 5% faster.

## December 2026: opt-in quantizer segmentation

`--segmentation` splits macroblocks at the mean local luma activity and
uses finer quantizers for smoother regions. The activity measure averages
the variance inside visible 4×4 blocks so that broad contrast changes do
not dominate. At most four qindex steps separate either segment from the
frame quantizer. RDO and the VP8 bitstream use the same segment deltas.

The following comparisons used the six prepared Commons PNGs at 320 and
896 pixels, the default filtered `bpred-rdo` mode, and paired
`-q 30, 55, 75, 90` encodes with segmentation off and on. Both decoders
produced identical pixels; RGB PSNR and luma SSIM were measured against the
original PNG on a shared portion of each rate–distortion curve.

| Allocation policy | Bytes at matched SSIM | RGB PSNR at matched bytes |
|---|---:|---:|
| Whole-macroblock variance, finer details by 8 qindex steps | +17.6% | -0.31 dB |
| Whole-macroblock variance, finer smooth regions by 8 steps | -0.1% | -0.36 dB |
| Local 4×4 variance, finer smooth regions by 4 steps | -1.5% | -0.05 dB |

On the three held-out 1920-pixel versions (`-q 35, 65, 90`), the gentler
policy used **0.5% fewer bytes at matched SSIM** but lost **0.12 dB RGB
PSNR** at matched size. The harbour photo saved 4.9% at matched SSIM;
the bird and chalk photos needed 2.6% and 0.9% more bytes, respectively.
The option stays off by default because the gains vary by image and do
not carry over to RGB PSNR.

## December 2026: automatic filter selection and follow-up audits

The default RDO mode now tries normal filter levels on a bounded sample
of reconstructed luma and chroma edges. It uses the decoder's scalar
filter kernels and retains the fixed qindex level unless the sampled
error improves. `--loopfilter` still selects the old fixed mapping.

On Windows ARM64 at `-q 35, 65, 90`, automatic selection saved **1.0% at
matched luma SSIM** on the six 320/896-pixel Commons inputs. It saved
**0.5%** on the three 1920-pixel versions at `-q 40, 65, 90`. Average RGB
PSNR at matched bytes was essentially unchanged on the smaller inputs
and gained 0.01 dB at 1920. Four of nine inputs improved in matched-SSIM
rate and the rest were unchanged in this sweep. The selection step had
less than 1% measured overhead against fixed filtering in the same build.
With filtering fixed, 18 paired encodes matched the previous build byte
for byte and total encode time was within 0.3%.

- **M11:** A milder two-index segmentation split still lost 0.03 dB
  RGB PSNR on average at matched bytes (up to 0.07 dB on one image),
  despite saving 1.3% at matched SSIM on the six smaller inputs. The
  existing four-index `--segmentation` remains opt-in.
- **M8/M9:** A more precise Q8 entropy-cost table needed 0.35% more bytes
  at matched SSIM and did not improve RGB PSNR, so it was not adopted.
  The optional entropy estimator now uses the same adaptive token
  probabilities for I16 and B_PRED decisions. The default dry-run
  estimator is unchanged. The six-case entropy sweep did not show a
  measurable quality change from this correction.
- **M2/M6:** Both experimental bool-writer shortcuts were byte-exact,
  but neither made the measured encodes faster. The production writer
  and integer forward transforms are unchanged.

## December 2026: context-aware 4×4 mode costs (M9)

With `--bpred-rdo-signal entropy`, the encoder now scores each 4×4 mode
from the VP8 keyframe probability table using the actual above and left
prediction modes. It applies the same costs during subblock search and
when comparing the finished 4×4 and 16×16 candidates.

On the six 320/896-pixel Commons inputs (`-q 30, 55, 75, 90`), the new
estimator used **5.8% fewer bytes at matched SSIM** than the old entropy
option and gained **0.17 dB RGB PSNR** at matched file size. Against the
production proxy default, it used **4.6% fewer bytes** and gained
**0.14 dB**, with paired encode times essentially unchanged. Both
quality measures improved on all six inputs.

At 1920 pixels (`-q 30, 55, 80`), it saved **1.4%** at matched SSIM and
gained **0.075 dB** on average against proxy. The Baya Weaver image
regressed by 5.4% in matched-SSIM bytes and 0.11 dB, so proxy remains the
default. These comparisons used the same `dwebp` 1.6.0 decoder and the
overlapping parts of the rate–distortion curves, without extrapolation.

## December 2026: VP8 token partitions (M12)

`--partitions 1|2|4|8` selects the number of VP8 token streams. Macroblock
row `r` goes to stream `r % count`, while coefficient probability contexts
still follow raster order across rows. The default is one partition, and
the measurements below used the serial writer.

On Windows ARM64, we encoded the nine prepared Commons images at `-q 75`,
rotating the order of the four partition counts between images. The total
sizes include the size table and partition flush bytes. Decode times are
the sum of per-image medians over three PPM runs.

| Partitions | Total bytes | Encode time | Decode time |
|---:|---:|---:|---:|
| 1 | 686,752 | 35.66 s | 0.211 s |
| 2 | 686,792 | 35.08 s | 0.204 s |
| 4 | 686,872 | 34.06 s | 0.217 s |
| 8 | 687,042 | 34.92 s | 0.204 s |

All 36 decoded images matched `dwebp`, and pixels were identical across
partition counts. The reported partition sizes matched `webpinfo`. Eight
partitions added 290 bytes across the corpus (0.04%); the timings do not
establish a serial speedup.

## Trellis, shortlist reuse, and parallel token jobs

The three switches are opt-in. The comparisons below used the same
prepared Commons PNGs and native Windows ARM64 executables.

- **M17 (`--trellis`):** The unrestricted AC search gained 0.19 dB
  RGB PSNR at matched bytes but needed 8.4% more bytes at matched SSIM.
  The guarded search keeps the original coefficients unless the trial
  passes local token-rate, pixel-error, and predictor-boundary checks.
  Across six 320/896-pixel inputs at `-q 25, 45, 65, 85`, the guarded
  search saved 0.07% at matched SSIM and gained 0.008 dB RGB PSNR at
  matched bytes. Across the three 1920-pixel versions at `-q 30, 55, 80`,
  it saved 0.10% and gained 0.005 dB, at about 8% more encode time. Those
  gains are too small to justify a default.
- **M18 (`--rdo-reuse`):** The second adaptive pass uses a six-mode
  SATD shortlist and also evaluates the first pass's winner if needed.
  On the same six inputs, paired encoding time improved by about 3%;
  matched-SSIM bytes fell 0.14% and RGB PSNR changed by +0.009 dB.
  The default search remains exhaustive.
- **M19 (`--parallel-tokens`):** The writer builds incoming row
  contexts in raster order and gives each partition a private output
  buffer. It follows [Greenfield's structured job model](https://github.com/MathiasSchindler/greenfield/blob/main/docs/threading.md):
  immutable inputs, disjoint outputs, no worker allocations or TLS,
  and every job joined before returning. The encoder uses native
  threads on Windows and Linux; it does not fork.

Parallel writing was byte-identical to serial writing. The paired
end-to-end run was about 2% faster for eight-partition `bpred` at 1920
pixels and about 6% slower for four-partition `bpred-rdo` at 320/896
pixels. There is no reliable general speed gain yet, so the encoder
defaults to one partition and serial writing.

## Encoder profiling and milestone results

```sh
./build/encoder --profile --q 65 \
  images/commons/prepared/hong-kong-harbour-night-le1920.png output.webp \
  2> encoder-profile.csv
```

The CSV reports nanoseconds and counts for PNG inflate/unfilter, conversion,
both RDO passes, probability updates, loop-filter selection, token packing,
workers, and output. Macroblock timings sample about 1 in 128 macroblocks in
each analysis pass. `sample_*` values are sampled totals, not whole-frame
times. Some timers nest (for example `png_inflate` within `png`, and
`token_jobs` within `tokens`); do not sum nested rows.

On native Windows ARM64 at `--q 65`, PNG reading initially accounted for
87–99% of the measured stage time in four Commons cases. The inflater
rescanned Huffman lengths and symbols on every symbol lookup. Precomputing
canonical symbol ranges per tree removed that work. The isolated change
produced byte-identical WebPs:

| Input and mode | PNG before → after | Sum of top-level stages before → after |
|---|---:|---:|
| Baya Weaver 896, default | 1,131 → 23 ms | 1,301 → 198 ms |
| Hong Kong Harbour 1920, default | 10,039 → 127 ms | 11,126 → 1,218 ms |
| Pastel Chalks 896, `--trellis` | 2,066 → 40 ms | 2,372 → 353 ms |
| Pastel Chalks 1920, parallel `bpred` | 9,198 → 179 ms | 9,269 → 250 ms |

With PNG loading no longer dominant in RDO, the two passes on Baya 1920
took about 353 and 348 ms, versus 132 ms for PNG and 9 ms for tokens.
The measured B_PRED samples
attributed roughly 23–24% to DC refinement, 18–27% to coefficient-rate
estimation, and 19% to forward transform and quantization on Baya 896
and Harbour 1920. On Chalks 896 with `--trellis`, the trellis accounted
for about 31% of sampled B_PRED time. These are instrumented hot-path
estimates, not hardware-counter measurements.

**M20:** Forced parallel writing still assigns one job per partition.
Auto mode leaves small frames serial and assigns four jobs to 4/8
partitions at 4,096 macroblocks or more, including the calling thread.
Both use a parent-owned slab
with disjoint bounded writer slices. All scheduling variants produced
exactly the serial bytes. At 1920 pixels, auto with eight partitions
changed median `bpred` token time from 8.31 to 8.93 ms on Baya,
27.94 to 22.85 ms on Harbour, and 9.07 to 7.18 ms on Chalks (five paired
runs). The rule is useful to try, not reliable enough to turn on by default.

**M21:** The shared-AC prototypes matched 300,000 individual transforms
including signed-16-bit boundaries. The first prototype also reproduced
every Commons encode exactly, but analysis was slower on several photos.
The best revised kernel tied three ordinary IDCTs in an isolated ARM64
benchmark (54.5 vs. 54.3 ms for two million realistic-range triplets,
including input generation). The original path was retained.

**M22:** Deduplicating candidate levels and sharing cost computations
across the three entropy contexts preserved all 40,000 tested B_PRED
coefficient blocks and reduced the native microbenchmark time from 142 to 128
ms (including call overhead). The separate `--trellis-i16` and
`--trellis-uv` trials use the selected predictors and keep DC fixed.
Before comparing them, I16 reconstruction was corrected to insert
the already-dequantized Y2-derived DC after dequantizing luma AC,
matching the decoder.

Native Windows ARM64, three Commons photos at 320/896/1920 pixels,
qualities 35/50/65/80. Decoded with `dwebp`; rate and RGB PSNR deltas
use interpolation only over the shared metric ranges. Each cell below
is **matched-SSIM bytes / matched-size RGB PSNR**:

| Change and baseline | 320/896 (6 inputs) | 1920 (3 inputs) |
|---|---:|---:|
| I16 fix vs. previous reconstruction | −5.79% / +0.145 dB | −6.53% / +0.176 dB |
| `--trellis` vs. corrected default | −0.14% / +0.007 dB | −0.08% / +0.005 dB |
| Add I16 to `--trellis` | +0.003% / +0.0002 dB | +0.018% / −0.0001 dB |
| Add chroma to `--trellis` | −0.11% / +0.035 dB | −0.07% / +0.021 dB |

The I16 correctness fix is unconditional. The broader trellis trials
remain opt-in; I16 did not help and the chroma benefit was concentrated
in Chalks. The 1920-pixel versions test another resolution, not independent
held-out scenes. At quality 65, median analysis time on 320/896 and 1920
inputs rose 30% and 33% for basic `--trellis` over the corrected default.
Over basic trellis, adding I16 cost another 10% and 19%; adding chroma
cost 7% and 12%, respectively (five interleaved runs per input).

## Lossy encoder experiments: M21–M28

The fast default still uses greedy exhaustive B_PRED decisions. The new
implementation evaluates the baseline DC residual first, skips DC trials
when the minimum possible improvement is insufficient, and uses an exact
integer residual shift when the first-pass narrowing cannot wrap. It
also reuses the winner's residual at reconstruction. A separate exact
shortcut skips coefficient-rate estimation if distortion plus the mode
signal cost already cannot beat the incumbent. Extreme lambda values
that can wrap the old 32-bit score are excluded from that shortcut.

The DC decisions and residuals matched a pre-change differential test on
100,000 blocks, including signed extremes. Across six Commons scenes,
four qualities (including 0 and 100), and six existing configurations,
all 144 WebP files matched the previous encoder byte for byte.
On the six 896-pixel versions at quality 65, six alternating native
Windows ARM64 runs per configuration gave a median **10.7% lower
default CLI time** and **10.8% lower analysis time**. Instrumented
B_PRED samples spent 9.9% less time in DC refinement and 54.9% less
time on coefficient-rate estimates. The changes were measured together;
the sampled substage reductions are not separate end-to-end speedups.

For the quality trials, each point used three native ARM64 encodes at
quality 20/40/60/80 on the six 320-pixel scenes. All 264 WebP files
matched `dwebp` pixel for pixel. `[lo, hi]` below is the range of
per-scene SSIMULACRA2 deltas over shared log-rate intervals only.
Timing changes are medians of paired per-image/quality CLI ratios.

| Experiment and comparator | Tuning time | Evaluation time | Evaluation SSIMULACRA2 |
|---|---:|---:|---:|
| Sparse-block gate (`--trellis-fast`) vs. B_PRED + chroma trellis | −14.5% | −16.7% | [−0.074, +0.003] |
| `--chroma-sharp` vs. default | +1.3% | +0.6% | [−0.170, +0.092] |
| `--segmentation-detail` vs. ordinary segmentation | +1.0% | +5.1% | [0.000, +0.166] |
| Two-wide lookahead vs. greedy | +32.5% | +33.9% | [−0.099, +0.040] |
| Four-wide lookahead vs. greedy | +64.8% | +65.6% | [−0.037, +0.045] |

The **M22** trellis gate skips blocks with fewer than two nonzero ACs. It
kept evaluation RGB PSNR within 0.002 dB of full trellis. It remains an
opt-in modifier, not a new default. **M26** uses a bounded fixed-point
chroma correction approximating the inverse of the decoder's averaged
bilinear reconstruction. Conversion added a median 0.081 ms at 320 px.
It improved tuning SSIMULACRA2 by 0.14–2.08 points, but the gains did
not carry over consistently to the evaluation scenes.

For **M27**, detail-aware segmentation discounts high chroma gradients
in the variance classifier so fewer such blocks get the coarser quantizer.
The lookahead trials compare two adjacent horizontal B_PRED blocks, using
each branch's reconstructed right edge, coefficient context and mode
signal cost for the second block. These are local approximate RDO scores;
the quality measurements use the final deblocked RGB. Neither lookahead
width justified its CPU cost, so the controls are opt-in.

For **M24–M25**, the benchmark now reports matched intervals and can
refine a coarse quality grid around each cap and save hash-verified
winners. On the 320-pixel evaluation scenes at 0.8 bpp, refining a
four-point grid with radius two added 0.23, 1.19, and 0.00 SSIMULACRA2
points to our envelope. The refined result still lost to `cwebp` on all
three; the larger gain also left about a third of its cap unused.
This is not evidence for a production target-size controller.

For **M28**, 4,416 tuning blocks selected a 120% SATD gap, with 98.1%
minimum-cost recall versus 95.6% for fixed-six, but about nine candidates
instead of six. The independent trace contained 5,088 evaluation blocks.
At 320 px the fitted shortlist was 9.1% slower than fixed-six and 9.2%
slower than `--rdo-reuse` in separate paired CLI measurements. Higher
recall alone did not meet the speed gate.

The [benchmark guide](quality.md#lossy-encoder-experiments-at-fixed-byte-budgets)
documents how to reproduce the reports. Windows ARM64 passed the Commons
oracle suite, including the new flags and trace parity. Linux x86-64
cross-built without a C runtime; Linux execution and timings were not
verified in this run.

## Historical baseline and tuning

We start from this baseline (256px, QS=40/60/80, MODE=bpred):

```
== Summary (ours - lib) ==
Size-matched: positive Δ means ours better quality
SSIM-matched: bytes ratio < 1 means ours smaller
- antpilla.jpg @256px: ΔPSNR=-4.857 dB  ΔSSIM=-0.02554  bytes_ratio@SSIM=1.588
- crane.jpg @256px:    ΔPSNR=-3.447 dB  ΔSSIM=-0.01112  bytes_ratio@SSIM=1.835
- penguin.jpg @256px:  ΔPSNR=-6.200 dB  ΔSSIM=-0.05333  bytes_ratio@SSIM=1.668

Overall: ΔPSNR=-4.835 dB  ΔSSIM=-0.02999  bytes_ratio@SSIM=1.697
```

## Start here (TL;DR)

- Default encoder mode is now `--mode bpred-rdo`.
- Default token probabilities mode is now `--token-probs adaptive`.
- Experimental alternative: `--token-probs adaptive2`.
- Current `bpred-rdo` defaults (used by the harness when you only pass `--loopfilter`): `--bpred-rdo-rate dry-run` and `--bpred-rdo-qscale-uv-ac 130` (plus `--bpred-rdo-quant ac-deadzone --bpred-rdo-ac-deadzone 70`).
- Use `--mode bpred` when you want the simple baseline/reference path.
- Use `--token-probs default` to disable adaptive coefficient probabilities
  in the B_PRED modes for a controlled comparison.

Note: older log entries below sometimes mention the then-default `--mode bpred`.
- Quick compare (prints both Overalls):

```sh
OURS_FLAGS="--loopfilter" ./scripts/enc_bpred_rdo_tune.sh
OURS_FLAGS="--loopfilter" ./scripts/enc_bpred_rdo_tune.sh images/commons-hq
```

- Fast local tuning sweep for `bpred-rdo` (no libwebp):

```sh
python3 scripts/enc_bpred_rdo_lambda_sweep.py images/commons-hq \
   --sizes 256 --qs 40 60 80 \
   --mul 1 2 3 4 6 8 --div 1 2 3 4 -j 4
```

- After any change: run `make test` and record the `Overall:` lines below.

## Baseline + 6 experiments (repeatable, vs libwebp)

This is the “next iteration” playbook: a fixed baseline definition, fixed corpora, fixed commands, and six concrete experiments to try one-at-a-time.

### Baseline definition (for these experiments)

Baseline = our current defaults in `bpred-rdo` with loopfilter enabled via the harness:

- Our encoder mode: `MODE=bpred-rdo`
- Our extra flags: `OURS_FLAGS="--loopfilter"`
- Current bpred-rdo defaults (when no extra tuning flags are passed):
   - `--bpred-rdo-rate dry-run`
   - `--bpred-rdo-quant ac-deadzone --bpred-rdo-ac-deadzone 70`
   - `--bpred-rdo-qscale-uv-ac 130` (other qscales default 100)
   - `--token-probs adaptive`

Reference = libwebp `cwebp -q Q` (via the harness).

### Fixed corpora

- Corpus A (commons-hq, photos): `images/commons-hq/*.jpg` is optional local
  data, not a checked-in fixture.
- Corpus B (Commons micro, three photos): `images/commons/originals/*.jpg`.
  Prepare it with `python3 scripts/prepare_commons_corpus.py --fetch-only`.

### Standard cwebp comparison commands

These are the commands to run after each change. They print the per-image summary and the `Overall:` line.

Prerequisites: the [Linux x86-64 build](README.md#build), an image converter
such as ImageMagick, and `cwebp` and `dwebp`. Set `LIBWEBP_BIN_DIR` if the
oracle tools are not found automatically.

Commons-hq (photos):

```sh
LIBWEBP_BIN_DIR="$HOME/libwebp/examples" \
   JOBS=8 SIZES="512 1024" QS="40 60 80" \
   MODE=bpred-rdo OURS_FLAGS="--loopfilter" \
   ./scripts/enc_vs_cwebp_quality.sh images/commons-hq/*.jpg | tail -n 40
```

Commons micro (3):

```sh
LIBWEBP_BIN_DIR="$HOME/libwebp/examples" \
   JOBS=8 SIZES="512 1024" QS="40 60 80" \
   MODE=bpred-rdo OURS_FLAGS="--loopfilter" \
   ./scripts/enc_vs_cwebp_quality.sh images/commons/originals/*.jpg | tail -n 40
```

Optional: if you want an “old baseline path” comparison (not the default encoder behavior anymore), run the same but with `MODE=bpred`.

### Experiment 1 — Loopfilter parameter mapping

Goal: improve perceived quality / SSIM at a given size by better qindex→(level, sharpness, deltas) mapping.

Change:
- Modify `enc_vp8_loopfilter_from_qindex()` in [src/encoder/enc_loopfilter.c](src/encoder/enc_loopfilter.c).

What to try:
- Adjust `filter_level` and `sharpness` bucket thresholds.
- Consider enabling simple deltas only if it consistently helps on photos.

Acceptance:
- On the standard commands above, improve `bytes_ratio@SSIM` or reduce the magnitude of ΔSSIM/ΔPSNR without obvious regressions.
- Keep `make test` green; if loopfilter header fields change, update the pinned loopfilter gate only if the change is intentional.

### Experiment 2 — Improve intra mode decision distortion metric

Goal: pick better predictors so residual energy drops (quality improves at same size, or bits drop at same quality).

Change:
- Work in the bpred-rdo decision loops in [src/encoder/enc_recon.c](src/encoder/enc_recon.c).

What to try (one at a time):
- Replace pixel-domain SSE with a transform-domain proxy (SATD / Hadamard) for candidate ranking.
- For 4x4 bpred: try a two-stage search (fast prune then full eval).
- For chroma: experiment with U and V cost weighting (still deterministic).

Acceptance:
- Improve `bytes_ratio@SSIM` on commons-hq while not regressing the 3-image commons micro set.

### Experiment 3 — RDO: tune lambda schedule and scaling

Goal: better rate–distortion tradeoff (usually “smaller at same SSIM”).

Change:
- Update `rdo_lambda_from_qindex()` in [src/encoder/enc_recon.c](src/encoder/enc_recon.c), or add a deterministic alternative schedule.

What to try:
- Piecewise schedules by qindex bucket (especially to behave better at low qualities).
- Allow different lambda scaling for Y vs UV decisions (still deterministic).

How to test:
- Use the standard commands, plus quick sweeps via the existing tuning knobs:
   - `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul N --bpred-rdo-lambda-div M"`

Acceptance:
- Show a measurable improvement in `bytes_ratio@SSIM` on commons-hq without meaningful SSIM regression.

### Experiment 4 — Rate term improvements (beyond “dry-run coeff tokens”)

Goal: make the rate estimate closer to real VP8 bit cost so decisions improve.

Change area:
- Encoder-side estimators and dry-run helpers: [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c)
- RDO integration: [src/encoder/enc_recon.c](src/encoder/enc_recon.c)

What to try:
- Improve mode signaling cost modeling (use entropy-coded bit estimates consistently).
- Make the coeff token rate use the “learned” probs (adaptive/adaptive2) more consistently in the second-pass estimation.
- If experimenting with additional dry-run scope, keep determinism and avoid per-subblock resets that destroy context.

How to test:
- Compare `OURS_FLAGS="--loopfilter --bpred-rdo-rate proxy|entropy|dry-run"`.
- If changing default behavior, rerun both corpora.

Acceptance:
- Better `bytes_ratio@SSIM` (primary) with stable ΔSSIM (secondary).

### Experiment 5 — Quantization shaping (DC/AC, Y/UV, per-band)

Goal: spend bits where SSIM benefits most.

Change:
- Quant step selection/scaling in [src/encoder/enc_quant.c](src/encoder/enc_quant.c) and [src/encoder/enc_quality_table.c](src/encoder/enc_quality_table.c).
- bpred-rdo-only knobs are applied during analysis in [src/encoder/enc_recon.c](src/encoder/enc_recon.c).

What to try:
- Split tuning for DC vs AC (already supported by flags); try small deltas around 100.
- Add a deterministic per-band weighting (matrix-like behavior) if you want to go further.

How to test:
- Standard commands, plus sweeps using:
   - `--bpred-rdo-qscale-y-dc`, `--bpred-rdo-qscale-y-ac`, `--bpred-rdo-qscale-uv-dc`, `--bpred-rdo-qscale-uv-ac`
   - `--bpred-rdo-quant ac-deadzone --bpred-rdo-ac-deadzone N`

Acceptance:
- Improve commons-hq `bytes_ratio@SSIM` without obvious “color wash” or texture collapse (quick visual spot-check on a couple images at QS=40 helps).

### Experiment 6 — Token probability adaptation strategy

Goal: reduce entropy coding overhead without changing reconstruction.

Change:
- Probability update logic and selection is in [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c).

What to try:
- Iterate on `adaptive2` heuristics (prior strengths, min sample thresholds, update savings vs overhead model).
- Consider making thresholds depend on qindex bucket (still deterministic).

How to test:
- Standard commands with:
   - `OURS_FLAGS="--loopfilter --token-probs adaptive"`
   - `OURS_FLAGS="--loopfilter --token-probs adaptive2"`

Acceptance:
- Any consistent reduction in `bytes_ratio@SSIM` on commons-hq without a ΔSSIM regression.

## Principles

- Make changes **one lever at a time**.
- Always keep:
  - `make test` green on the Commons corpus
  - byte-stable output for unchanged encoder settings and manifests
- Use `make test-deep` for synthetic milestone checks when investigating a
  regression.
- Measure improvements using a fixed harness and write down results.

## Tooling (what we already have)

- Regression guardrail (our own baseline):
  - `./scripts/enc_quality_check.sh` (uses `scripts/enc_quality_expected.txt`)
- Ad-hoc comparison vs libwebp:
  - `LIBWEBP_BIN_DIR=$HOME/libwebp/examples ./scripts/enc_vs_cwebp_quality.sh ...`

Recommended “standard comparison” command while iterating:

```sh
LIBWEBP_BIN_DIR="$HOME/libwebp/examples" \
  SIZES="256" \
  QS="40 60 80" \
  MODE=bpred \
  ./scripts/enc_vs_cwebp_quality.sh images/commons/originals/*.jpg \
  | tail -n 30
```

When you believe you’ve improved quality, run a broader sweep:

```sh
LIBWEBP_BIN_DIR="$HOME/libwebp/examples" \
  SIZES="256 512 1024" \
  QS="10 20 30 40 50 60 70 80 90" \
  MODE=bpred \
  ./scripts/enc_vs_cwebp_quality.sh images/commons/originals/*.jpg
```

## Standard 512/1024px comparison (fixed corpora)

These runs match the larger-photo benchmarks we’ve been using for recent tuning.

Fixed corpora:

- Photo corpus A (12 optional local files): `images/commons-hq/commons-NNNNN.jpg`
  with IDs `00047`, `00068`, `00080`, `00087`, `00161`, `00165`, `00179`,
  `00188`, `00204`, `00209`, `00232`, and `00256`.

- Micro corpus B: the three [pinned Commons originals](images/README.md).

Standard commands:

```sh
JOBS=8 SIZES="512 1024" QS="40 60 80" MODE=bpred-rdo OURS_FLAGS="--loopfilter" \
   ./scripts/enc_vs_cwebp_quality.sh images/commons-hq/*.jpg | tail -n 40

JOBS=8 SIZES="512 1024" QS="40 60 80" MODE=bpred-rdo OURS_FLAGS="--loopfilter" \
   ./scripts/enc_vs_cwebp_quality.sh images/commons/originals/*.jpg | tail -n 40
```

Recommended opt-in (single flag preset):

```sh
# Experimental: enables SATD-based pruning in bpred-rdo 4x4 mode search.
# This is NOT the encoder default; use it explicitly when benchmarking.
OURS_FLAGS="--loopfilter --bpred-rdo-satd-prune-k 8"
```

## Success criteria

We want to move these metrics in the right direction:

- **Same size → better quality**: ΔSSIM and ΔPSNR should approach 0 and become positive.
- **Same quality → smaller files**: `bytes_ratio@SSIM` should approach 1 and go **below 1**.

## Step-by-step implementation plan

### Step 0 — Make comparisons apples-to-apples (1 day)

1) Confirm we’re comparing the same “features”:
   - Run comparisons with our loopfilter both off and on.
   - Command:
     - `MODE=bpred` baseline (already done)
     - Add a loopfilter variant by running:
          - our side (explicit baseline mode): `./build/encoder --mode bpred --loopfilter ...`
       - (if needed, extend `scripts/enc_vs_cwebp_quality.sh` to optionally pass `--loopfilter`)

Implementation touchpoints:
- Comparison harness: `scripts/enc_vs_cwebp_quality.sh` (supports `OURS_FLAGS`, e.g. `OURS_FLAGS="--loopfilter"`).
- Encoder CLI flag: `src/encoder_main.c` (`--loopfilter|--lf`).

2) Decide a standard for comparisons for the week:
   - Recommend: keep `MODE=bpred` fixed (set it explicitly; don’t rely on encoder defaults), and always enable `--loopfilter` during quality comparisons.

Deliverable:
- A documented “standard comparison command” to re-run after each change.

### Step 1 — Loop filter defaults + better parameter mapping (fast win)

Hypothesis: our images look blocky/harsh relative to libwebp; loop filtering is a large part of baseline VP8 visual quality.

1) Ensure loopfilter is easy to enable and has deterministic parameters.
   - If `--loopfilter` is optional today, keep it optional for correctness gates.
   - For *quality comparisons*, prefer always enabling it.

2) Improve qindex → filter params mapping.
   - Target: increase SSIM especially at lower bitrates.
   - Implementation approach:
     - Start with a simple mapping table keyed by qindex buckets.
     - Tune `filter_level` and `sharpness` first; keep deltas simple.

Implementation touchpoints:
- qindex→params mapping: `src/encoder/enc_loopfilter.c` (`enc_vp8_loopfilter_from_qindex`).
- Header plumbing into VP8 stream: `src/encoder_main.c` uses `enc_vp8_build_keyframe_*_ex(..., &lf, ...)`.
- Bitstream writer consumes params here: `src/encoder/enc_vp8_tokens.c` (writes simple/level/sharpness/lfdelta).

3) Measure:
   - Re-run the standard comparison command and record the new summary.

4) Safety:
   - Run `make test`.
   - If output changes are expected, update *quality baseline* only when you are confident the change is an improvement:
     - `./scripts/enc_quality_check.sh --update`

Deliverable:
- Improved SSIM at same size with loopfilter enabled.

### Step 2 — Fix intra prediction selection (high impact)

Hypothesis: we choose suboptimal prediction modes, increasing residual energy and wasting bits.

1) Implement a deterministic per-macroblock mode decision using SSE.
   - For each macroblock:
     - evaluate a small set of candidate predictors
     - compute SSE of residual vs original
     - pick the best predictor
   - Start with 16x16 only (DC / V / H / TM), then refine 4x4 bpred.

2) Make sure prediction uses reconstructed neighbors (true intra).

3) Measure:
   - Standard comparison command.
   - If SSIM improves but filesize grows, proceed to Step 3 (rate term).

4) Safety:
   - Run `make test`.
   - Keep ultra parity (should stay green if you don’t use libc).

Deliverable:
- Significant improvement in ΔSSIM and ΔPSNR at size-matched points.

Implementation touchpoints:
- Encode entrypoints (in-loop recon):
   - `src/encoder/enc_recon.c`
      - `enc_vp8_encode_dc_pred_inloop()`
      - `enc_vp8_encode_i16x16_sad_inloop()` / `enc_vp8_encode_i16x16_uv_sad_inloop()`
      - `enc_vp8_encode_bpred_uv_sad_inloop()`
- Mode selection code paths:
   - I16 mode selection loop (SAD): `enc_vp8_encode_i16x16_uv_sad_inloop()`
   - B_PRED 4x4 mode selection (SAD): `enc_vp8_encode_bpred_uv_sad_inloop()`

### Step 3 — Add a lightweight rate term (RDO-lite)

Hypothesis: pure SSE picks modes that look good but spend too many bits; we need to trade off distortion vs rate.

1) Add a cost function:

- $J = D + \lambda \cdot R$

Where:
- $D$ is SSE (or SATD if you add it later)
- $R$ is a proxy for bit-cost

2) Implement the simplest bit-cost estimate first:
   - Option A: count tokens / non-zeros as a proxy for rate
   - Option B: do a “dry-run” encode of candidate modes into a scratch bitwriter and take actual bitcount

3) Tune $\lambda$ as a function of qindex (or quality).

4) Measure:
   - Look for bytes_ratio@SSIM decreasing toward 1.

Deliverable:
- Better “same quality → smaller files” outcome.

### Step 4 — Quantization improvements (tables + heuristics)

Hypothesis: our quantization is not allocating bits where the human eye (and SSIM) benefits.

1) Improve per-block / per-plane quant handling:
   - Luma vs chroma quant differences
   - DC vs AC quant weighting

2) Add simple dead-zone / rounding tweaks (must remain deterministic).

3) Measure:
   - SSIM (primary) and PSNR (secondary)
   - Track bytes_ratio@SSIM

Deliverable:
- More SSIM for same bytes, especially on natural images.

### Step 5 — Probability tables / token coding efficiency

Hypothesis: our entropy coding is not as efficient as libwebp; even if prediction is good, we spend more bits.

1) Add better probability adaptation (still deterministic).
   - For a first iteration: per-frame fixed tables derived from simple counts.

2) Ensure bitwriter correctness remains fully test-gated.

Deliverable:
- Smaller files at the same SSIM.

## How to iterate (tight loop)

For each step/change:

1) Implement one focused change.
2) Run: `make test`.
3) Run the standard comparison command and paste the summary into this doc under “Progress log”.

Fast inner-loop (runs both modes and prints both Overalls):

```sh
./scripts/enc_bpred_rdo_tune.sh images/commons/originals/baya-weaver.jpg
```

Broader (still small) micro-corpus:

```sh
./scripts/enc_bpred_rdo_tune.sh
```
4) If it’s an improvement, consider updating our quality regression baseline:
   - `./scripts/enc_quality_check.sh --update`

Optional tuning knobs (for quick A/B experiments; defaults are unchanged unless you set them):
- `ENC_ADAPTIVE_PRIOR_STRENGTH=<N>` (default 64)
- `ENC_ADAPTIVE_MIN_TOTAL=<N>` (default 0; set to 32 to match the old “min_total=32” cutoff)

## Progress log

- 2026-01-10 baseline rerun after promoting `--bpred-rdo-qscale-uv-ac 130` (512/1024px QS 40/60/80, `MODE=bpred-rdo`, `OURS_FLAGS="--loopfilter"`, vs libwebp):
   - commons-hq (12): Overall: ΔPSNR=-2.175 dB  ΔSSIM=-0.00746  bytes_ratio@SSIM=1.114
   - micro corpus (3): Overall: ΔPSNR=-1.638 dB  ΔSSIM=-0.00445  bytes_ratio@SSIM=1.074

- 2026-01-10 Experiment 6: token probability adaptation check (`--token-probs adaptive2`, and adaptive prior strength):
   - Baseline (default `--token-probs adaptive`, same setup as above):
      - commons-hq: Overall bytes_ratio@SSIM=1.114
      - micro:      Overall bytes_ratio@SSIM=1.074
   - `--token-probs adaptive2`:
      - commons-hq: Overall bytes_ratio@SSIM=1.116 (slightly worse)
      - micro:      Overall bytes_ratio@SSIM=1.074 (neutral)
   - `--token-probs adaptive` with `ENC_ADAPTIVE_PRIOR_STRENGTH=32`:
      - commons-hq: Overall bytes_ratio@SSIM=1.110 (small win)
      - micro:      Overall bytes_ratio@SSIM=1.074 (neutral)
   - `--mb-skip` (with default token probs = `adaptive`):
      - commons-hq: Overall bytes_ratio@SSIM=1.115 (neutral/slightly worse)
      - micro:      Overall bytes_ratio@SSIM=1.074 (neutral)
   - Conclusion: keep `adaptive` as default; keep `adaptive2` opt-in. The prior-strength tweak is promising but small; leave it as an opt-in knob unless it holds up on broader corpora.

- 2026-01-10 consolidated baseline + experiments (512/1024px QS 40/60/80 MODE=bpred-rdo; corpora: local commons-hq photos + 3-image micro):
   - Baseline at the start of the iteration (`OURS_FLAGS="--loopfilter"`):
      - commons-hq (12): Overall: ΔPSNR=-0.642 dB  ΔSSIM=-0.00769  bytes_ratio@SSIM=1.149
      - micro corpus (3): Overall: ΔPSNR=-0.443 dB  ΔSSIM=-0.00492  bytes_ratio@SSIM=1.100
   - Experiment 1 promoted: bpred-rdo rate estimator `--bpred-rdo-rate dry-run` is now the default.
      - commons-hq (12) with `OURS_FLAGS="--loopfilter --bpred-rdo-rate dry-run"`: Overall: ΔPSNR=-0.644 dB  ΔSSIM=-0.00769  bytes_ratio@SSIM=1.144
      - micro corpus (3) with `OURS_FLAGS="--loopfilter --bpred-rdo-rate dry-run"`: Overall: ΔPSNR=-0.445 dB  ΔSSIM=-0.00492  bytes_ratio@SSIM=1.096
   - Experiment 2 promoted: UV AC quant scaling `--bpred-rdo-qscale-uv-ac 115` was set as the default at the time (superseded by Experiment 5).
      - commons-hq (12) with `OURS_FLAGS="--loopfilter --bpred-rdo-qscale-uv-ac 115"`: Overall: ΔPSNR=-1.395 dB  ΔSSIM=-0.00761  bytes_ratio@SSIM=1.131
      - micro corpus (3) with `OURS_FLAGS="--loopfilter --bpred-rdo-qscale-uv-ac 115"`: Overall: ΔPSNR=-0.997 dB  ΔSSIM=-0.00452  bytes_ratio@SSIM=1.083
   - Experiment 3 implemented but not promoted: `--token-probs adaptive2` (deterministic prior schedule + min sample thresholds)
      - commons-hq (12) with `OURS_FLAGS="--loopfilter --token-probs adaptive2"`: Overall: ΔPSNR=-1.390 dB  ΔSSIM=-0.00761  bytes_ratio@SSIM=1.131
      - micro corpus (3) with `OURS_FLAGS="--loopfilter --token-probs adaptive2"`: Overall: ΔPSNR=-0.944 dB  ΔSSIM=-0.00452  bytes_ratio@SSIM=1.083
   - Notes: `--token-probs adaptive2` is effectively neutral vs `adaptive` on these corpora; keep it opt-in for now. `make test`: OK.

- 2026-01-09 baseline (256px QS 40/60/80 MODE=bpred):
  - Overall: ΔPSNR=-4.835 dB  ΔSSIM=-0.02999  bytes_ratio@SSIM=1.697

- 2026-01-09 loopfilter enabled (256px QS 40/60/80 MODE=bpred, `OURS_FLAGS="--loopfilter"`):
   - Overall: ΔPSNR=-4.773 dB  ΔSSIM=-0.02659  bytes_ratio@SSIM=1.697

- 2026-01-10 standard comparison rerun (macOS `sips` resize fallback, 256px QS 40/60/80 MODE=bpred, `OURS_FLAGS="--loopfilter"`):
   - Overall: ΔPSNR=-5.645 dB  ΔSSIM=-0.02894  bytes_ratio@SSIM=1.694

- 2026-01-10 loopfilter param mapping v1 (qindex→level/sharpness):
   - Implemented a new deterministic piecewise mapping in [src/encoder/enc_loopfilter.c](src/encoder/enc_loopfilter.c).
   - Updated the pinned header-field gate in [scripts/enc_m10_loopfilter_expected.txt](scripts/enc_m10_loopfilter_expected.txt).
   - Sanity metrics on the in-repo synthetic corpus (30 images, q=75, `LOOPFILTER=1`), comparing *new mapping* vs *previous mapping*:
      - Mean ΔPSNR_RGB: -0.011795 dB
      - Mean ΔSSIM_Y:   -0.000018
   - Conclusion: essentially neutral on this corpus; needs tuning on natural images via `enc_vs_cwebp_quality.sh`.

- 2026-01-10 loopfilter param mapping v2 (slightly stronger levels for mid/high qindex):
   - Change: in [src/encoder/enc_loopfilter.c](src/encoder/enc_loopfilter.c), add `level += 1` at qindex ≥32, ≥64, ≥96 (sharpness still 0).
   - Results vs libwebp (512/1024px QS 40/60/80, `MODE=bpred-rdo`, `OURS_FLAGS="--loopfilter"`):
      - commons-hq (12): Overall: ΔPSNR=-1.394 dB  ΔSSIM=-0.00755  bytes_ratio@SSIM=1.127 (prev 1.131)
      - micro corpus (3): Overall: ΔPSNR=-1.002 dB  ΔSSIM=-0.00445  bytes_ratio@SSIM=1.083 (unchanged)
   - Notes: small but measurable win on commons-hq; keep and iterate further only if it keeps improving.

- 2026-01-10 Experiment 2: bpred-rdo 4x4 SATD prune stage (two-stage search):
   - Added an optional Hadamard/SATD pre-score to prune the 4x4 intra candidate set before the existing quantization-aware RDO evaluation.
   - New flag: `--bpred-rdo-satd-prune-k N` (default `0` = disabled; evaluate all 10 VP8 4x4 intra modes).
   - Safety guard: pruning is only applied when qindex is not extremely low (currently disabled for qindex < 12).
   - Results vs libwebp (512/1024px QS 40/60/80, `MODE=bpred-rdo`, `OURS_FLAGS="--loopfilter --bpred-rdo-satd-prune-k 8"`):
      - commons-hq (12): Overall: ΔPSNR=-1.372 dB  ΔSSIM=-0.00758  bytes_ratio@SSIM=1.117 (prev 1.127)
      - micro corpus (3): Overall: ΔPSNR=-0.968 dB  ΔSSIM=-0.00446  bytes_ratio@SSIM=1.081 (prev 1.083)
   - Notes:
      - `k=4` regressed micro on this sweep (Overall bytes_ratio@SSIM=1.126); `k=8` looks best so far.
	  - Wider QS sweep (30..80) on micro (512/1024px, `OURS_FLAGS="--loopfilter --bpred-rdo-satd-prune-k 8"`): Overall bytes_ratio@SSIM=1.154 (baseline `--loopfilter` was 1.156).

- 2026-01-10 Experiment 3: quick lambda scaling sweep (bpred-rdo `--bpred-rdo-lambda-mul`):
   - Goal: see if a small tweak to lambda scaling improves `bytes_ratio@SSIM` on commons-hq without regressing micro.
   - Setup: 512/1024px QS 40/60/80, `MODE=bpred-rdo`, `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul N"`.
   - commons-hq (12) Overall `bytes_ratio@SSIM`:
      - `mul=8`:  1.123
      - `mul=10`: 1.127 (current default)
      - `mul=12`: 1.118 (best in this sweep)
      - `mul=14`: 1.123
   - micro corpus (3) validation:
      - `mul=8`:  Overall bytes_ratio@SSIM=1.083
      - `mul=12`: Overall bytes_ratio@SSIM=1.083
   - Conclusion: `mul=12` is a very small win on commons-hq and neutral on micro; keep defaults unchanged until we see a larger/clearer improvement on broader corpora.

- 2026-01-10 Experiment 4: mode signaling cost modeling (`--bpred-rdo-signal entropy`):
   - Motivation: make the RDO “rate” term include a more realistic cost for signaling intra modes (beyond the dry-run coeff token bitcount).
   - Implementation notes (in [src/encoder/enc_recon.c](src/encoder/enc_recon.c)):
      - Keep the tuned proxy cost for per-subblock 4x4 bpred modes (bmode). Entropy-based per-subblock signaling caused large regressions.
      - For macroblock y-mode and UV 8x8 mode, `--bpred-rdo-signal entropy` uses the existing bool-coder bit estimators from [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c), but as a **relative** cost (delta vs the cheapest symbol in that tree) to avoid adding a constant penalty to all modes.
   - Results vs libwebp (512/1024px QS 40/60/80, `MODE=bpred-rdo`):
      - Baseline (`OURS_FLAGS="--loopfilter"`):
         - commons-hq (12): Overall bytes_ratio@SSIM=1.127
         - micro corpus (3): Overall bytes_ratio@SSIM=1.083
      - Entropy signaling (`OURS_FLAGS="--loopfilter --bpred-rdo-signal entropy"`):
         - commons-hq (12): Overall: ΔPSNR=-1.392 dB  ΔSSIM=-0.00869  bytes_ratio@SSIM=1.140
         - micro corpus (3): Overall: ΔPSNR=-1.030 dB  ΔSSIM=-0.00463  bytes_ratio@SSIM=1.085
   - Conclusion: regresses commons-hq slightly and is neutral-to-slightly-worse on micro; keep default `--bpred-rdo-signal proxy`. `make test`: OK.

- 2026-01-10 Experiment 5: quant shaping sweep (chroma AC scale, `--bpred-rdo-qscale-uv-ac`):
   - Motivation: spend fewer bits on chroma texture when SSIM is dominated by luma, to improve size-at-SSIM without harming overall SSIM.
   - Setup: 512/1024px QS 40/60/80, `MODE=bpred-rdo`.
   - Baseline (`OURS_FLAGS="--loopfilter"`):
      - commons-hq (12): Overall bytes_ratio@SSIM=1.127
      - micro corpus (3): Overall bytes_ratio@SSIM=1.083
   - Sweep results (vs libwebp):
      - `--bpred-rdo-qscale-uv-ac 120`:
         - commons-hq: Overall bytes_ratio@SSIM=1.124
         - micro:      Overall bytes_ratio@SSIM=1.080
      - `--bpred-rdo-qscale-uv-ac 125`:
         - commons-hq: Overall bytes_ratio@SSIM=1.120
         - micro:      Overall bytes_ratio@SSIM=1.076
      - `--bpred-rdo-qscale-uv-ac 130`:
         - commons-hq: Overall bytes_ratio@SSIM=1.114 (best in this sweep)
         - micro:      Overall bytes_ratio@SSIM=1.074
      - `--bpred-rdo-qscale-uv-ac 135` / `140`: slightly worse than `130` on commons-hq in this sweep.
   - Conclusion: `--bpred-rdo-qscale-uv-ac 130` looks like a small but consistent win on these two corpora; promote it to the new default.

- 2026-01-10 Step 2 (bpred mode selection):
   - Tried switching B_PRED (4x4) and UV (8x8) selection from SAD → pixel-domain SSE in [src/encoder/enc_recon.c](src/encoder/enc_recon.c).
   - Result: `make test` caught regressions via `enc_quality_check.sh` (so this is **not** enabled by default).
   - Follow-up: added an **experimental** mode `--mode bpred-rdo` that is quantization-aware:
      - For each candidate predictor mode, it simulates `ftransform → quantize → dequant → inverse → reconstruct` and scores SSE vs original.
      - At the time, the default mode was still `--mode bpred` and all tests stayed green (today default is `--mode bpred-rdo`).
   - Files:
      - [src/encoder/enc_recon.c](src/encoder/enc_recon.c) (new `enc_vp8_encode_bpred_uv_rdo_inloop()`)
      - [src/encoder_main.c](src/encoder_main.c) (new `--mode bpred-rdo`)
      - [src/encoder/enc_recon.h](src/encoder/enc_recon.h) (new entrypoint)
   - Quick spot-check at q=75 on a few `images/synthetic/tiny/png-in/*` (baseline `bpred` vs `bpred-rdo`):
      - blockcheck2_16x16_255_000_000_000_255_000.png: PSNR_RGB 7.58 → 10.50, SSIM_Y 0.386 → 0.998
      - checker_16x16_017_034_051_254_253_252.png:     PSNR_RGB 31.65 → 33.56, SSIM_Y 0.99951 → 0.99993
      - hgrad_16x16_255_000_000_000_255_000.png:       PSNR_RGB 36.69 → 37.43, SSIM_Y 0.99282 → 0.99669
   - Next: run the standard `enc_vs_cwebp_quality.sh` harness with `MODE=bpred` and our `--mode bpred-rdo` to see if this is a real win on natural images.

- 2026-01-10 `bpred-rdo` vs libwebp on natural images (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - Overall: ΔPSNR=-14.236 dB  ΔSSIM=-0.14422  bytes_ratio@SSIM=2.334
   - Conclusion: not competitive yet; this is distortion-only mode choice and needs an explicit rate term ($J=D+\lambda R$).

- 2026-01-10 `bpred-rdo` RDO-lite v1 (added a simple rate proxy + $\lambda$(qindex), 256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - Overall: ΔPSNR=-12.796 dB  ΔSSIM=-0.11254  bytes_ratio@SSIM=2.022
   - Notes: mode scoring now uses $J=D+\lambda R$, where $R$ is a cheap proxy (non-zero quantized coeff count, DC weighted) and $\lambda$ grows with qindex.
   - Conclusion: directionally better (smaller `bytes_ratio@SSIM`, less negative ΔPSNR/ΔSSIM), but still far from competitive.

- 2026-01-10 `bpred-rdo` RDO-lite v2 (tuned $\lambda$ schedule, 256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - Overall: ΔPSNR=-12.715 dB  ΔSSIM=-0.10821  bytes_ratio@SSIM=1.994
   - Notes: same $R$ proxy as v1; increased rate weight ($\lambda$) to reduce over-spending.
   - Conclusion: small but real improvement vs v1 (bytes ratio drops below 2.0; ΔPSNR/ΔSSIM slightly closer to 0).

- 2026-01-10 `bpred-rdo` tuning knobs (runtime $\lambda$ scaling):
   - Added two flags to scale the $\lambda$(qindex) schedule without recompiling:
      - `--bpred-rdo-lambda-mul N`
      - `--bpred-rdo-lambda-div N`
   - Design note: we intentionally keep only two intra strategies (`bpred` and experimental `bpred-rdo`) to avoid mode sprawl.
   - Current defaults (only used when `--mode bpred-rdo`): `mul=10`, `div=1`, `rate=dry-run`, `quant=ac-deadzone`, `ac-deadzone=70`, `qscale-y-dc=100`, `qscale-y-ac=100`, `qscale-uv-dc=100`, `qscale-uv-ac=130`.
   - 2026-01-10 follow-up: retune the default $\lambda$ scaling at larger photo sizes (SIZES=1024, QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`):
      - Commons HQ baseline (mul=8, div=1):  Overall: ΔPSNR=-0.636 dB  ΔSSIM=-0.00716  bytes_ratio@SSIM=1.164
      - Commons HQ tuned (mul=10, div=1):    Overall: ΔPSNR=-0.700 dB  ΔSSIM=-0.00717  bytes_ratio@SSIM=1.163
      - Commons baseline (mul=8, div=1):     Overall: ΔPSNR=-0.539 dB  ΔSSIM=-0.00446  bytes_ratio@SSIM=1.112
      - Commons tuned (mul=10, div=1):       Overall: ΔPSNR=-0.460 dB  ΔSSIM=-0.00445  bytes_ratio@SSIM=1.112
      - Conclusion: `mul=10 div=1` is neutral-to-slightly-better on photo corpora without regressing the general `images/commons` set; make it the new default.
   - Files:
      - [src/encoder_main.c](src/encoder_main.c)
      - [src/encoder/enc_recon.h](src/encoder/enc_recon.h)
      - [src/encoder/enc_recon.c](src/encoder/enc_recon.c)

- 2026-01-10 `bpred-rdo` tuning knob: experimental quant tweak (AC deadzone):
   - New flag (only affects `--mode bpred-rdo`): `--bpred-rdo-quant <default|ac-deadzone>`.
   - Intent: encourage more zero AC coefficients during RDO evaluation (rate win) at some distortion cost.
   - New flag: `--bpred-rdo-ac-deadzone N` (threshold percent of step; higher => stronger deadzone).
   - Results vs libwebp, 3-image set (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`):
      - Default quant:          Overall: ΔPSNR=-0.778 dB  ΔSSIM=-0.00630  bytes_ratio@SSIM=1.320
      - AC deadzone @75%:       Overall: ΔPSNR=-0.541 dB  ΔSSIM=-0.00875  bytes_ratio@SSIM=1.117
      - AC deadzone @60%:       Overall: ΔPSNR=-0.313 dB  ΔSSIM=-0.00292  bytes_ratio@SSIM=1.206
   - Validation vs libwebp, commons-hq (12 photos, 256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`):
      - Default quant:          Overall: ΔPSNR=-0.622 dB  ΔSSIM=-0.00635  bytes_ratio@SSIM=1.281
      - AC deadzone @60%:       Overall: ΔPSNR=-0.537 dB  ΔSSIM=-0.00613  bytes_ratio@SSIM=1.185
   - Conclusion: @60% is a consistent improvement in bytes_ratio@SSIM without hurting SSIM overall; make this the default for `bpred-rdo`.

   - 2026-01-10 follow-up: retune `--bpred-rdo-ac-deadzone` on commons-hq at larger sizes (SIZES=512 1024, QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
      - @60%: bytes_ratio@SSIM=1.195
      - @70%: bytes_ratio@SSIM=1.149
      - Conclusion: @70% is a consistent size win on photo corpora; update the `bpred-rdo` default.

- 2026-01-10 `bpred-rdo` tuning harness + new photo corpus:
   - Used a small, photo-heavy local corpus in `images/commons-hq/`.
   - Added fast iteration harnesses:
      - `scripts/enc_bpred_rdo_local_fast.sh` (local-only: ours encode + ours decode + metrics)
      - `scripts/enc_bpred_rdo_tune.sh` (vs libwebp: wraps `enc_vs_cwebp_quality.sh`)

- 2026-01-10 `bpred-rdo` $\lambda$ scaling sweep result (commons-hq, 256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - Baseline (`--bpred-rdo-lambda-mul 1 --bpred-rdo-lambda-div 1`):
      - Overall: ΔPSNR=-13.433 dB  ΔSSIM=-0.11806  bytes_ratio@SSIM=1.953
   - Tuned (`--bpred-rdo-lambda-mul 2 --bpred-rdo-lambda-div 1`):
      - Overall: ΔPSNR=-13.403 dB  ΔSSIM=-0.11161  bytes_ratio@SSIM=1.902

- 2026-01-10 `bpred-rdo` official bounded $\lambda$ sweep (commons-hq local-fast, SIZES=256 QS 40/60/80, mul={1,2,3,4,6,8}, div={1,2,3,4}):
   - Best setting from the sweep: `--bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1`
   - Validation vs libwebp on commons-hq (256px QS 40/60/80, `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1"`):
      - Overall: ΔPSNR=-13.042 dB  ΔSSIM=-0.10818  bytes_ratio@SSIM=1.884
   - Follow-up: set this as the built-in default for `bpred-rdo` to keep experimentation contained (no new modes).

- 2026-01-10 `bpred-rdo` $\lambda$ scaling on default mixed corpus (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - Baseline (`--bpred-rdo-lambda-mul 1 --bpred-rdo-lambda-div 1`):
      - Overall: ΔPSNR=-13.018 dB  ΔSSIM=-0.10562  bytes_ratio@SSIM=1.959
   - Tuned (`--bpred-rdo-lambda-mul 2 --bpred-rdo-lambda-div 1`):
      - Overall: ΔPSNR=-12.449 dB  ΔSSIM=-0.10459  bytes_ratio@SSIM=1.904

- 2026-01-10 `bpred-rdo` RDO-lite v3 (improved $R$ proxy: include coefficient magnitude, not just nnz):
   - Change: updated the cheap rate proxy to better correlate with actual token cost by using a small log2-like magnitude binning.
   - Files:
      - [src/encoder/enc_recon.c](src/encoder/enc_recon.c)
   - Results vs libwebp (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `bpred-rdo` defaults at the time mul=2/div=1):
      - Commons HQ (12 photos): Overall: ΔPSNR=-8.532 dB  ΔSSIM=-0.05651  bytes_ratio@SSIM=1.759
      - Default micro corpus (5 mixed): Overall: ΔPSNR=-7.924 dB  ΔSSIM=-0.04283  bytes_ratio@SSIM=1.774
   - Conclusion: large improvement in `bpred-rdo` quality/size vs earlier v2, while keeping default `bpred` unchanged.

- 2026-01-10 `bpred-rdo` RDO-lite v4 (rate proxy: add small mode signaling costs):
   - Change: add tiny fixed costs for UV mode signaling and 4x4 bpred mode signaling, and include them in $R$ alongside the coefficient-magnitude proxy.
   - Results vs libwebp (256px QS 40/60/80):
      - Commons HQ (12 photos, `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1"`): Overall: ΔPSNR=-4.848 dB  ΔSSIM=-0.02093  bytes_ratio@SSIM=1.547
      - Default micro corpus (5 mixed, `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1"`): Overall: ΔPSNR=-4.451 dB  ΔSSIM=-0.01824  bytes_ratio@SSIM=1.532
   - Notes:
      - This is still one experimental mode (`bpred-rdo`), no new mode sprawl.
      - `make test` remains green.

- 2026-01-10 `bpred-rdo` bounded $\lambda$ sweep after v3 $R$ proxy (commons-hq local-fast, SIZES=256 QS 40/60/80, mul={1,2,3,4,6,8}, div={1,2,3,4}):
   - Sweep winner on commons-hq: `--bpred-rdo-lambda-mul 8 --bpred-rdo-lambda-div 3`
   - Validation vs libwebp on commons-hq:
      - Overall: ΔPSNR=-8.810 dB  ΔSSIM=-0.05535  bytes_ratio@SSIM=1.755
   - Note: on the default mixed corpus, `mul=6/div=1` is still better overall, so we keep `mul=6/div=1` as the default for now.

- 2026-01-10 `bpred-rdo` combined-corpus default (commons-hq + micro, bounded sweep mul={1,2,3,4,6,8}, div={1,2,3,4}):
   - Goal: pick **one** reasonable default for `bpred-rdo` without mode sprawl or per-corpus “recommended flags”.
   - Sweep winner (local-fast): `--bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1`
   - Set this as the built-in default for `bpred-rdo`.

- 2026-01-10 zebra artifact forensics + mitigation (vertical brightening, macroblock-aligned):
   - Repro case (external corpus): `../imagenet/images/commons-00018.jpg` resized to 1024px, `q=30`.
   - Symptom in baseline `bpred`: large positive luma bias that increases towards the bottom of the frame (visible as light vertical “zebra” areas).
   - Added dependency-free tooling for investigating artifact dirs produced by `scripts/enc_vs_cwebp_quality.sh`:
      - `scripts/analyze_ppm_zebra.py`: per-column mean ΔY (and phase stats at period=16), plus coarse RGB/Cb/Cr deltas.
      - `scripts/ppm_to_png.py`: convert PPM→PNG and generate luma-diff heatmaps.
   - Mitigation experiment (kept in experimental `--mode bpred-rdo` only to keep baseline gates stable):
      - Add a small DC-only post-quant refinement during mode evaluation in [src/encoder/enc_recon.c](src/encoder/enc_recon.c).
      - Tries DC deltas in [-1..+1] and accepts only if it improves a boundary-weighted SSE score.
   - Result on the repro case: `bpred-rdo` reduces global luma bias substantially vs baseline (and reduces bottom-third brightening), while `make test` remains green because baseline `bpred` is unchanged.

- 2026-01-10 Step 2 continuation: `bpred-rdo` can choose I16 vs B_PRED (RDO-lite at macroblock level):
   - Change: extend `--mode bpred-rdo` to decide per macroblock between I16 (modes 0..3) and B_PRED (mode 4), using the same quant-aware $J=D+\lambda R$ scoring.
   - Safety: `make test` stays green because this work was isolated behind `--mode bpred-rdo` (at the time, the default mode was still `--mode bpred`).
   - Vs libwebp on the original 3-image set (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
      - Baseline `MODE=bpred`: Overall: ΔPSNR=-5.645 dB  ΔSSIM=-0.02894  bytes_ratio@SSIM=1.694
      - `MODE=bpred-rdo` (proxy-era defaults at the time: `--bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1`): Overall: ΔPSNR=-3.560 dB  ΔSSIM=-0.01527  bytes_ratio@SSIM=1.422
   - Quick $
     \lambda$ sweep on the same set (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`):
      - `mul=4 div=1`: Overall: ΔPSNR=-3.807 dB  ΔSSIM=-0.01594  bytes_ratio@SSIM=1.523
      - `mul=6 div=1`: Overall: ΔPSNR=-3.560 dB  ΔSSIM=-0.01527  bytes_ratio@SSIM=1.422
      - `mul=8 div=1`: Overall: ΔPSNR=-3.625 dB  ΔSSIM=-0.01553  bytes_ratio@SSIM=1.539
   - Conclusion: `mul=6 div=1` remains the best of these three on this set (especially for bytes_ratio@SSIM).

- 2026-01-10 Step 2 continuation: UV DC refinement + broader validation:
   - Change: apply the same small DC-only post-quant refinement to chroma blocks during UV mode evaluation in `bpred-rdo`.
   - 3-image set impact (256px QS 40/60/80): essentially neutral, with a tiny bytes_ratio@SSIM improvement (1.422 → 1.421).
   - Commons HQ (12 photos) vs libwebp (256px QS 40/60/80, `OURS_FLAGS="--loopfilter --bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1"`):
      - `MODE=bpred`:     Overall: ΔPSNR=-5.794 dB  ΔSSIM=-0.03562  bytes_ratio@SSIM=1.701
      - `MODE=bpred-rdo`: Overall: ΔPSNR=-4.504 dB  ΔSSIM=-0.02074  bytes_ratio@SSIM=1.532
   - Negative result: tried switching 4x4 mode scoring SSE to a boundary-weighted SSE (to protect future predictors), but it regressed Overall on the 3-image set, so it was reverted.

- 2026-01-10 Step 2 continuation: weight I16 Y2 rate higher (neutral):
   - Change: in `bpred-rdo` I16 evaluation, weight the rate proxy of the Y2 (WHT/DC) block by 2x.
   - Result: no measurable change on the 3-image set and no change in the commons-hq Overall at the current defaults, so we keep it but it’s not a win by itself.

- 2026-01-10 Step 2 continuation: tried a more token-like residual rate proxy (regressed; reverted):
   - Change: modified `rdo_rate_proxy4x4()` in [src/encoder/enc_recon.c](src/encoder/enc_recon.c) to be zigzag/EOB/zero-run aware (closer to the VP8 token stream structure).
   - Result: large regressions on the 3-image baseline set even after re-tuning $\lambda$.
      - Example (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`, `mul=6 div=1`): Overall: ΔPSNR=-6.804 dB  ΔSSIM=-0.03453  bytes_ratio@SSIM=1.756
      - This is much worse than the previous magnitude-only proxy at the same knobs: Overall: ΔPSNR=-3.571 dB  ΔSSIM=-0.01527  bytes_ratio@SSIM=1.421
   - Conclusion: the “token-like” proxy was too punitive/miscalibrated for our current $\lambda$(qindex) scale; we reverted to the prior magnitude-based proxy.

- 2026-01-10 Step 2 continuation: entropy-style token cost as the rate term (big win so far):
   - Change: added an optional `bpred-rdo` rate estimator that approximates VP8's coefficient token coding cost (tree walk with default probs) and uses that as $R$ in $J=D+\lambda R$.
   - New flag (only affects `--mode bpred-rdo`): `--bpred-rdo-rate <proxy|entropy|dry-run>` (default is now `dry-run`).
   - Results vs libwebp, 3-image set (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`):
      - `--bpred-rdo-rate entropy --bpred-rdo-lambda-mul 8 --bpred-rdo-lambda-div 1`: Overall: ΔPSNR=-0.778 dB  ΔSSIM=-0.00630  bytes_ratio@SSIM=1.320
      - Previous proxy default (`--bpred-rdo-rate proxy --bpred-rdo-lambda-mul 6 --bpred-rdo-lambda-div 1`): Overall: ΔPSNR=-3.571 dB  ΔSSIM=-0.01527  bytes_ratio@SSIM=1.421
   - Results vs libwebp, commons-hq (12 photos, 256px QS 40/60/80):
      - Proxy default:  Overall: ΔPSNR=-4.504 dB  ΔSSIM=-0.02074  bytes_ratio@SSIM=1.532
      - Entropy (mul=8): Overall: ΔPSNR=-0.622 dB  ΔSSIM=-0.00635  bytes_ratio@SSIM=1.281
   - Notes:
      - This keeps “mode sprawl” contained: still one experimental mode (`bpred-rdo`), just a runtime knob.
      - `make test` remains green.

- 2026-01-10 Step 2 continuation: tried adding entropy-style mode signaling costs (regressed; reverted):
   - Change attempt: in `--bpred-rdo-rate entropy`, also include entropy-estimated signaling costs for keyframe ymode/uv mode/bmode (tree/prob-based) in the rate term.
   - Result: massive regression vs libwebp on the 3-image set, so this was reverted. Example (256px QS 40/60/80, `OURS_FLAGS="--loopfilter"`, `MODE=bpred-rdo`, `--bpred-rdo-rate entropy --bpred-rdo-lambda-mul 8 --bpred-rdo-lambda-div 1`):
      - Regressed: Overall: ΔPSNR≈-8.6 dB  ΔSSIM≈-0.047  bytes_ratio@SSIM≈1.85
      - Restored after revert: Overall: ΔPSNR=-0.778 dB  ΔSSIM=-0.00630  bytes_ratio@SSIM=1.320
   - Conclusion: our coefficient-token entropy estimator is a strong win, but extending it to mode signaling needs better calibration/context handling.

- 2026-01-10 tooling: lambda sweep script supports `--rate`:
   - Change: [scripts/enc_bpred_rdo_lambda_sweep.py](scripts/enc_bpred_rdo_lambda_sweep.py) now supports `--rate proxy|entropy` to sweep lambda for either rate estimator.

- 2026-01-10 larger Commons/Commons-HQ focus (512/1024px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
   - `images/commons/*.{jpg,png}` (7 images):
      - `MODE=bpred`:     Overall: ΔPSNR=-9.913 dB  ΔSSIM=-0.04541  bytes_ratio@SSIM=1.984
      - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.657 dB  ΔSSIM=-0.00566  bytes_ratio@SSIM=1.212
   - `images/commons-hq/*.jpg` (12 images):
      - `MODE=bpred`:     Overall: ΔPSNR=-10.166 dB  ΔSSIM=-0.05335  bytes_ratio@SSIM=2.008
      - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.718 dB  ΔSSIM=-0.00501  bytes_ratio@SSIM=1.233

- 2026-01-10 loopfilter param mapping v2 (aligned to libwebp defaults):
   - Updated [src/encoder/enc_loopfilter.c](src/encoder/enc_loopfilter.c) to better match `cwebp`’s default keyframe loopfilter fields (notably `sharpness=0` and lower `level` for most qindex values).
   - Updated the pinned header-field gate in [scripts/enc_m10_loopfilter_expected.txt](scripts/enc_m10_loopfilter_expected.txt).
   - Rerun vs libwebp on larger Commons/Commons-HQ (512/1024px QS 40/60/80, `OURS_FLAGS="--loopfilter"`):
      - `images/commons/*.{jpg,png}`:
         - `MODE=bpred`:     Overall: ΔPSNR=-9.912 dB  ΔSSIM=-0.04558  bytes_ratio@SSIM=1.983
         - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.650 dB  ΔSSIM=-0.00584  bytes_ratio@SSIM=1.212
      - `images/commons-hq/*.jpg`:
         - `MODE=bpred`:     Overall: ΔPSNR=-10.167 dB  ΔSSIM=-0.05350  bytes_ratio@SSIM=2.008
         - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.718 dB  ΔSSIM=-0.00524  bytes_ratio@SSIM=1.233
   - Conclusion: essentially neutral on these corpora; keep for closer apples-to-apples with libwebp.

- 2026-01-10 Step 5 (token coding efficiency): adaptive coefficient probabilities (experimental flag)
   - Implemented `--token-probs <default|adaptive|adaptive2>` in [src/encoder_main.c](src/encoder_main.c).
   - Added keyframe coefficient probability adaptation (counts token branches, emits selective prob updates, then encodes tokens using the updated tables):
      - [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c)
      - [src/encoder/enc_vp8_tokens.h](src/encoder/enc_vp8_tokens.h)
   - Safety: `make test` stays green; default output unchanged unless the flag is used.
   - Vs libwebp on larger Commons/Commons-HQ with `OURS_FLAGS="--loopfilter --token-probs adaptive"` (512/1024px QS 40/60/80):
      - `images/commons/*.{jpg,png}`:
         - `MODE=bpred`:     Overall: ΔPSNR=-9.794 dB  ΔSSIM=-0.04505  bytes_ratio@SSIM=1.839
         - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.417 dB  ΔSSIM=-0.00342  bytes_ratio@SSIM=1.151
      - `images/commons-hq/*.jpg`:
         - `MODE=bpred`:     Overall: ΔPSNR=-9.945 dB  ΔSSIM=-0.05178  bytes_ratio@SSIM=1.891
         - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.634 dB  ΔSSIM=-0.00456  bytes_ratio@SSIM=1.181
   - Conclusion: clear win in bytes_ratio@SSIM (and slightly better ΔPSNR/ΔSSIM) on large photo corpora.

- 2026-01-10 Step 5 follow-up: make adaptive coeff probs more stable
   - Change: added simple smoothing/prior toward default probs and ignored tiny prob changes to reduce overfitting/noisy updates in `--token-probs adaptive`.
   - File: [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c)
   - Safety: `make test` stays green; still opt-in.
   - Sanity run vs libwebp on the default micro corpus (5 images, 512/1024px QS 40/60/80, `OURS_FLAGS="--loopfilter --token-probs adaptive"`):
      - `MODE=bpred`:     Overall: ΔPSNR=-9.049 dB  ΔSSIM=-0.04631  bytes_ratio@SSIM=1.722
      - `MODE=bpred-rdo`: Overall: ΔPSNR=-0.718 dB  ΔSSIM=-0.00460  bytes_ratio@SSIM=1.178

- 2026-01-10 Step 5 (token coding efficiency): mb_skip_coeff signaling + token omission (experimental flag)
   - Added `--mb-skip` (opt-in) in [src/encoder_main.c](src/encoder_main.c).
   - Encoder now can signal per-macroblock `mb_skip_coeff` in partition 0 and omit coefficient tokens for macroblocks that are fully zero.
   - Implementation: [src/encoder/enc_vp8_tokens.c](src/encoder/enc_vp8_tokens.c)
   - Safety: `make test` stays green; default output unchanged unless `--mb-skip` is used.
   - TODO: benchmark impact on `bytes_ratio@SSIM` alongside `--token-probs adaptive`.

(append new entries here as we improve)

- 2026-01-10 default settings update (commons-hq driven): enable adaptive token probs by default
   - Change: set encoder default to `--token-probs adaptive` because it consistently improves `bytes_ratio@SSIM` vs libwebp on large photo corpora.
   - Files:
      - [src/encoder_main.c](src/encoder_main.c)
      - The former `enc_ultra_parity_check.sh` pinned `--token-probs default`
        for the old cross-build parity check. See [cleanup.md](cleanup.md).
