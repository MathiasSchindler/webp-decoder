# src/

This folder contains the decoder and encoder implementations, now organized by runtime component rather than by development milestone.

- `common/`: platform-neutral I/O interface and formatting
- `vp8/`: VP8 primitives, including operations shared by both directions
	- quant lookup/factor derivation
	- inverse WHT/DCT transforms
	- B_PRED 4x4 intra prediction
	- YUV420-to-RGB conversion and upsampling

## Decoder

- `decoder/`: consolidated decoder implementation
	- RIFF/WebP container parsing
	- VP8 frame headers, bool decoder, trees, coefficient tokens
	- reconstruction and loopfilter
	- YUV->RGB PPM output and PNG writer

## Encoder

- `encoder/`: consolidated encoder implementation
	- PNG input, RIFF writer, VP8 bool/bit writing
	- RGB→YUV conversion and padding helpers
	- forward transform and encoder-specific quantization
	- tokenization/entropy coding, loopfilter params
	- in-loop reconstruction + mode decision drivers

## Entrypoints

- `main.c`: `build/decoder` CLI
- `encoder_main.c`: `build/encoder` CLI
- `arch/`: codec kernel selection, x86 SIMD, and CPU-specific ABI helpers
- `platform/`: file I/O, clocks, process startup, and nolibc runtime support.
  Linux x86-64 uses system calls; Windows ARM64 uses Win32 system APIs.
- `quality/`: PSNR and SSIM helpers used by development tools, not the codec binaries

Both build entry points use [sources.txt](sources.txt) for the portable
translation units. Keep OS headers, system calls, and CPU intrinsics out of
the codec and CLI sources. Keep scalar reference implementations with the
codec and put only CPU-specific kernels and their selection headers under
`arch/`. The nolibc runtime lives under `platform/`.

See [decoder performance](../performance.md) for build variants and profiling.
