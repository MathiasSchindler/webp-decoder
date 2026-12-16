# Encoder quality metrics — PSNR and SSIM

Date: 2026-01-09

This document describes the **quality regression** gate for the lossy VP8 encoder.
It complements (does not replace) the existing correctness/oracle gates.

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
