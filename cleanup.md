# Completed repository cleanup

This page records the outcome of the January 2026 cleanup plan. The
architecture and build instructions in that plan were superseded in June
2026; the old `make ultra` commands and binary names are not current.

## Source layout

The decoder and encoder milestone directories were consolidated into
[`src/decoder/`](src/decoder/) and [`src/encoder/`](src/encoder/). Common
VP8 primitives, including prediction, inverse transforms, and quantization
tables, live in [`src/vp8/`](src/vp8/). See [the source map](src/README.md).

## Runtime and determinism

The separate libc and nolibc encoder variants were retired. The current build
produces only `build/decoder` and `build/encoder`; both use the Linux x86-64
syscall runtime. The historical cross-build `enc_ultra_parity_check.sh` is no
longer part of `make test`. Current encoder manifests gate deterministic
behavior and quality.

The encoder uses committed [gamma tables](src/encoder/enc_gamma_tables.c) and
a [quality-to-quantizer table](src/encoder/enc_quality_table.c), with no
runtime floating-point table generation. [The table generator](tools/gen_enc_tables.c)
is a development tool, not a runtime dependency.

## Validation and naming

[`scripts/run_all.sh`](scripts/run_all.sh) runs the Commons decoder and
encoder checks for `make test`. `make test-deep` invokes the milestone gates,
including the executable checks in [`scripts/smoke_binaries.sh`](scripts/smoke_binaries.sh).
See [the scripts guide](scripts/README.md) for oracle tools and test artifacts.
