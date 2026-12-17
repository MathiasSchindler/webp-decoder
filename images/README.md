# Test image corpus

## Checked-in regression fixtures

The offline fixtures live under [synthetic/](synthetic/) for targeted
investigation. Run `make test-deep` when you need the milestone and
synthetic coverage rather than the routine photo checks.

| Group | Contents |
|---|---|
| `tiny/` | 16×16 encoder PNG inputs and the paired WebPs and reference PNGs used by the decoder gates |
| `generated/webp/` | Deterministic patterns at sizes that exercise macroblock boundaries |
| `legacy/` | Older PNG/WebP fixture pairs retained for regression coverage; their provenance has not been audited |

[`m5_generate_more_testimages.sh`](../scripts/m5_generate_more_testimages.sh)
recreates the generated WebPs with `cwebp`. The PPM inputs are deterministic
and generated temporarily, so they are not checked in.

Routine tests use the separate Commons photo corpus below. This repository
does not ship its originals or derivatives.

## Recreate the Wikimedia Commons corpus

Run from the repository root with Python 3.8+, ImageMagick 7 (`magick`) and
libwebp's `cwebp` on `PATH`:

```sh
python3 scripts/prepare_commons_corpus.py
```

After preparation, `make test` runs the photo-based oracle checks;
`python scripts/smoke_platform.py` runs a focused photo check on Windows or
Linux without the oracle tool.

Use `python` instead of `python3` if that's how Python is installed. No image
tools are needed for `--fetch-only`. When you already have the originals,
`--offline` verifies and uses them without making network requests.
With `--out-dir PATH` you can put the corpus on another drive; the default is
the Git-ignored `images/commons/` directory:

| Output | Contents |
|---|---|
| `originals/<id>.jpg` | Original Wikimedia Commons downloads, checked against pinned byte lengths and SHA-256 hashes |
| `prepared/<id>-le{320,896,1920}.png` | Auto-oriented RGB8 sRGB images, resized with Lanczos to fit the long-edge limit without upscaling or cropping, with metadata stripped |
| `generated-webp/<id>-le<edge>-q<quality>.webp` | Simple lossy WebP at qualities 20, 40, 60 and 80, using `cwebp -m 4` and no metadata |
| `provenance.json` | Source and attribution records, tool versions, preparation settings and hashes of the generated files |

The checked-in [source manifest](commons-sources.json) pins the original bytes
independently of tool versions. To reproduce derivative bytes, use the same
ImageMagick and libwebp builds as the run you are comparing and compare the
generated hashes; the same options alone do not guarantee identical bytes
across tool builds.

### Separate encoder evaluation split

```sh
python3 scripts/prepare_commons_corpus.py --split evaluation
```

This prepares three different scenes under `images/commons/evaluation/`
using the same sizes and preparation procedure. The original three
scenes still serve routine tests and tuning. The new scenes are for
evaluating frozen encoder choices; another size of a tuning photo is
not held-out data. `--out-dir` can relocate either split and `--offline`
works for both. [The evaluation manifest](commons-evaluation-sources.json)
pins the original bytes and attribution for:

| Image | Content | Creator and license |
|---|---|---|
| [Front of Jude's Church](https://commons.wikimedia.org/w/index.php?oldid=1246934269) | Architecture, fine high-contrast lines | Timothy A. Gonsalves, CC BY-SA 4.0 |
| [Milky way in Elbrus](https://commons.wikimedia.org/w/index.php?oldid=1259339443) | Smooth dark gradients, fine detail and noise | oliwok, CC BY 4.0 |
| [Emerald swift](https://commons.wikimedia.org/w/index.php?oldid=1248410468) | Saturated natural textures and edges | Charles J. Sharp, CC BY-SA 4.0 |

### Research splits

The original two sets are now known development data. The separate
[training](commons-training-sources.json), [validation](commons-validation-sources.json)
and [holdout](commons-holdout-sources.json) manifests add 28, 6 and 5
independent originals respectively. They do not enlarge `make test`.
Each pins the original file, Commons page and metadata revision, attribution
and license from Commons imageinfo. See the records for individual credits.
Public-domain records cite the Commons revision rather than a license URL.
Selection used Commons category members with imageinfo metadata, filtering
JPEG originals to 100,000-6,500,000 bytes and a long edge of at least
896 pixels. Reproduce the set from the pinned records, not a live category query.
The preparation changes are the same as above; these splits generate a
single q65 reference WebP per size. The benchmark creates its own quality grid.

```sh
python scripts/prepare_commons_corpus.py --check-splits
python scripts/prepare_commons_corpus.py --split training
python scripts/prepare_commons_corpus.py --split validation
python scripts/prepare_commons_corpus.py --split holdout
python scripts/prepare_commons_corpus.py --split fog
python scripts/prepare_commons_corpus.py --split confirm
python scripts/prepare_commons_corpus.py --split lowkey
```

Use `--offline` once originals are present. Downloads stop on errors, including
rate limits. The audit checks IDs, source hashes, URLs, pages and scene groups
across splits; give related images the same `scene_group` when adding records.
Inspect likely near-duplicates manually. The holdout was used for the frozen
R01-R13 defaults; don't tune against its scores.

The [confirmation split](commons-confirm-sources.json) adds eight Commons
originals for the frozen R27-R29 filter experiment. Original downloads were
checked against Commons file sizes and SHA-1 before pinning SHA-256. These
images are not part of the routine smoke test or the R39 training set.
The [low-key split](commons-lowkey-sources.json) separately checks R34
on dark backgrounds and stage photography. Some originals are smaller
than the requested edges; identical resizes are not independent examples.

The separate [fog split](commons-fog-sources.json) adds four forest scenes
for R14-R26. The [perceptual preset](../encoder.md#perceptual-photo-preset)
used `commons-146881886` for confirmation after the other three were used
for development. All four have now been measured. These are not night-scene tests.

## Attribution

The [source records in AVIF2](https://github.com/MathiasSchindler/avif2-experiment/tree/2893d0499173cd1a74287e915baa1efa64e0a264/images/sources/commons)
provided the reviewed Commons revisions and original-file hashes. The local
manifest identifies the title, author, source, credit line and license for each
image:

| Image | Creator | License |
|---|---|---|
| [Baya Weaver in Bhigwan August 2025 by Tisha Mukherjee 04](https://commons.wikimedia.org/w/index.php?oldid=1260205636) | Tisha Mukherjee | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| [Hong Kong Harbour Night 2019-06-11](https://commons.wikimedia.org/w/index.php?oldid=1234814215) | Benh LIEU SONG | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |
| [Pastellkreide -- 2025 -- 8665](https://commons.wikimedia.org/w/index.php?oldid=1249763715) | Dietmar Rabich | [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/) |

The project's CC0 dedication does not apply to these photos. If you share
generated images, retain the applicable attribution and license, and identify
the resizing and encoding as modifications. The generated `provenance.json`
records those changes and links each output to its source.
