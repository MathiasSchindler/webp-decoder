# Standalone WebP encoder and decoder

Two command-line tools for **lossy WebP still images**, built without libc or
external runtime libraries. Convert WebP to PNG, PPM, or raw YUV, or encode PNG
to WebP.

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
different output directory. Both Windows binaries use the portable codec
kernels. `-ppm-stream` works on both platforms, but `-ppm-worker` uses Linux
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
Use `--loopfilter` for fixed quantizer-based levels or `--no-loopfilter`
to disable it. Other modes keep filtering off unless `--loopfilter` is set.
Use `--segmentation` with `bpred-rdo` to try variance-based macroblock
quantization. It is off by default.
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
`--segmentation-detail` for chroma-aware bit allocation, and
`--rdo-lookahead 2|4` for horizontal block-pair search. None is enabled
by default. Use `--profile` to report encoder stage timings as CSV on
stderr without changing the WebP output.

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
