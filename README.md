# Standalone WebP encoder and decoder

Two command-line tools for **lossy WebP still images**, built without libc or
external runtime libraries. Convert WebP to PNG, PPM, or raw YUV, or encode PNG
to WebP.

## Build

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

The decoder supports simple lossy WebP files with one VP8 key frame and one
coefficient partition. It does not support lossless WebP, transparency,
animation, or the extended WebP container (including files with metadata
chunks).

## Encode PNG

```sh
./build/encoder input.png output.webp
./build/encoder --q 90 input.png output.webp
```

Quality ranges from 0 to 100 and defaults to 75. Input must be non-interlaced
8- or 16-bit grayscale or RGB PNG, with or without alpha. Indexed PNGs are not
supported. **Alpha is ignored**, so composite transparent images before
encoding if the background matters. Output is always lossy and opaque.

## Further reading

- [Decoder status and roadmap](plandec.md)
- [Encoder options and implementation status](planenc.md)
- [Feature proposals](features.md) and [encoder quality tuning](encoder.md)
- [Benchmarks and profiling](performance.md)
- [Validation tools](scripts/README.md) and [source layout](src/README.md)

The project is dedicated to the public domain under [CC0-1.0](LICENSE).
Development has been human-directed, with substantial LLM assistance and
comparison against libwebp.
