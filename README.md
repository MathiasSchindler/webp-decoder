# Standalone WebP encoder and decoder

Two command-line tools for **lossy WebP still images**, built without libc or
external runtime libraries. Convert WebP to PNG, PPM, or raw YUV, or encode PNG
to WebP.

## Try the browser encoder

The [static demo](docs/index.html) runs the C encoder locally in a Web Worker.
Open a JPEG, PNG or WebP, choose Default, Perceptual photo or Fast, and adjust
quality and deblocking. Drag the divider to compare, inspect the file size
change and download the WebP. Reset restores the default settings without
replacing your image.
Images are not uploaded. The browser decodes the input and displays the output;
the encoder receives canvas RGBA pixels with transparency flattened onto white.
The demo limits input to 12 megapixels and 16,383 pixels per side.

Serve the included files over HTTP, not `file://`:

```sh
python -m http.server 8000 --bind 127.0.0.1 --directory docs
```

Open <http://127.0.0.1:8000/>. For GitHub Pages, publish `/docs` from the
branch containing the demo. No build step is needed on the server.

After changing the encoder, rebuild `docs/encoder.wasm` with Python 3, Clang
with the wasm32 target and `wasm-ld`:

```sh
python scripts/build_wasm.py
```

Use `--clang` to specify the compiler path. No Emscripten or WASI SDK is needed.
Each encode uses a fresh instance with up to 512 MiB of linear memory. The
reported time covers encoding, not image loading or WebAssembly startup.

## Build on Linux x86-64

On Linux x86-64, with GNU Make and a C toolchain:

```sh
make
```

This creates `build/decoder` and `build/encoder`. The default decoder is tuned
for the build machine. To build for other x86-64 machines, use a fresh output
directory:

```sh
make BUILD_DIR=build/portable NATIVE=0
```

## Build on Windows ARM64

Install LLVM for Windows with Clang, LLD, `llvm-lib`, and the Windows ARM64
compiler builtins. The build does not require the Windows SDK, Visual Studio,
GNU Make, or a C runtime DLL. The executables use Windows system DLLs for
operating-system services.

From PowerShell:

```powershell
.\scripts\build_windows.ps1
.\build\windows-arm64\decoder.exe -png input.webp output.png
.\build\windows-arm64\encoder.exe input.png output.webp
```

Use `-Clang` to select a different LLVM installation and `-BuildDir` for a
different output directory. The Windows encoder uses `-O3` and NEON for
4x4 reconstruction error. Use `-EncoderOpt '-Os'` for a smaller binary,
`-ScalarSse` to test the portable error kernel, or `-Research` to also build
the conversion probe. `-ppm-stream` works on both platforms, but `-ppm-worker` uses Linux
processes and is not available on Windows. Use Command Prompt or PowerShell
7.4+ to redirect binary PPM stdout to a file on Windows.

Prepare the [Commons photo corpus](images/README.md) before running tests.
On Linux, `make test` validates the photo corpus against libwebp. On Windows
or Linux, `python scripts/smoke_platform.py` runs a focused photo check.
Use `make test-deep` on Linux for synthetic and milestone diagnostics.

## Decode WebP

```sh
./build/decoder -png input.webp output.png
./build/decoder -ppm input.webp output.ppm
./build/decoder -info input.webp
```

Use `-yuvf input.webp output.i420` for raw, filtered I420 or `-yuv` for
unfiltered I420. Raw output has no header; it contains Y, U, and V planes in
that order.

`-dump_mb input.webp csv` exports all macroblocks in raster order.
`-dump_mb input.webp probs` writes the 1,056 coefficient probability bytes
in plane, band, context, tree-node order. See the [map comparison](quality.md#encoder-research-tools).

For large images, `-ppm-stream` uses less memory, and `-ppm-worker` uses
a second process for faster output when another CPU core is available:

```sh
./build/decoder -ppm-stream input.webp > output.ppm
./build/decoder -ppm-worker input.webp > output.ppm
```

Both write to standard output. If decoding fails, discard the partial output.

The decoder supports simple lossy WebP files with one VP8 key frame and
1, 2, 4, or 8 coefficient partitions. It does not support lossless WebP,
transparency, animation, or the extended WebP container (including files
with metadata chunks).

## Encode PNG

```sh
./build/encoder input.png output.webp
./build/encoder --q 90 input.png output.webp
```

Quality ranges from 0 to 100 and defaults to 75. Input must be non-interlaced
8- or 16-bit grayscale or RGB PNG, with or without alpha. Indexed PNGs are not
supported. **Alpha is ignored**, so composite transparent images before
encoding if the background matters. Output is always lossy and opaque.
The default `bpred-rdo` mode selects deblocking from reconstructed edges.
At q1-24, automatic photo search now favors a gentler filter on close
scores when both sample halves agree. Use `--loopfilter-auto` to restore
the previous edge-only selection.
Use `--loopfilter` for fixed quantizer-based levels or `--no-loopfilter`
to disable it. Other modes keep filtering off unless `--loopfilter` is set.

At quality above zero, `bpred-rdo` automatically uses a single search pass,
fractional entropy costs and chroma-aware segmentation for images with at
least 262,144 pixels and mean converted Y of at least 64. Segmentation
weakens at high quality. Smaller or darker images keep the two-pass search.
Use `--rdo-legacy` to restore the previous defaults on any input.
Explicit RDO tuning, trellis, segmentation, chroma or token probability
options start from the previous settings, so existing experiments still
select their original policies. Profiling and tracing do not change selection.

For photographs, try `encoder --photo-trial perceptual input.png output.webp`.
This opt-in preset adjusts which luma frequencies are retained, varies local
bit allocation, and corrects chroma using decoder upsampling. It generally
improves perceptual quality but can increase file size at the same `--q`.
`--loopfilter-soft` separately caps automatic deblocking at two thirds of
the fixed level. Explicit filter choices override the preset. See the
[measurements and exceptions](encoder.md#perceptual-photo-preset).

For a dark photograph with a distinct subject against a flat background,
try `--photo-trial directional-edges`. It can select the faster photo search
and protect bright or colorful edges without forcing it on star fields.
This can increase file size at the same quality and is experimental, particularly at
very low quality. See [photo trials](encoder.md#r27-r40-photographic-trials)
and the [offline maximum-effort search](quality.md#r27-r40-reproduction).

Use `--partitions 2`, `--partitions 4`, or `--partitions 8` to split tokens
by macroblock row. `--parallel-tokens` writes those partitions concurrently
on Linux x86-64 and Windows ARM64 without changing the bytes.
`--parallel-tokens-auto` keeps small frames serial and uses four workers
for 4/8 partitions at 4,096 macroblocks or more. The default is one
partition and serial writing.

`--trellis`, `--trellis-i16`, and `--trellis-uv` run independent AC
coefficient trials with dry-run `bpred-rdo`; add `--trellis-fast` to
skip blocks with fewer than two nonzero AC coefficients. Experimental
alternatives include `--chroma-sharp` for 4:2:0 pre-emphasis,
`--segmentation` for luma-only or `--segmentation-detail` for chroma-aware
bit allocation with a fixed maximum delta, and `--rdo-lookahead 2|4` for
horizontal block-pair search. Use `--profile` to report encoder stage timings as CSV on
stderr without changing the WebP output.

The default search evaluates I16 first, skips 4x4 candidates that cannot
win on signaling cost alone and counts arithmetic shifts instead of writing
temporary token bytes. These optimizations preserve the encoded bytes.
The automatic photo policy changes the encoded bytes.
See [measurements](encoder.md#automatic-photo-search)
and the [experiment guide](quality.md#encoder-research-tools).

## Further reading

- [Decoder status and roadmap](plandec.md)
- [Encoder options and implementation status](planenc.md)
- [Feature proposals](features.md) and [encoder quality tuning](encoder.md)
- [Benchmarks and profiling](performance.md)
- [Validation tools](scripts/README.md) and [source layout](src/README.md)
- [Test images and reproducible Commons photo corpus](images/README.md)

The project is dedicated to the public domain under [CC0-1.0](LICENSE).
Development has been human-directed, with substantial LLM assistance and
comparison against libwebp.
