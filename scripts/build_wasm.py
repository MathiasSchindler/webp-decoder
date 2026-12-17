"""Build the static browser demo with Clang and wasm-ld, without a sysroot."""
import argparse
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--clang", default="clang")
    args = parser.parse_args()
    sources = []
    for line in (ROOT / "src" / "sources.txt").read_text().splitlines():
        group, path = line.split()
        if group in ("shared", "encoder") and path != "src/encoder/enc_png.c":
            sources.append(Path(path))
    platform = Path("src", "platform")
    output = Path("docs", "encoder.wasm")
    output.parent.mkdir(exist_ok=True)
    subprocess.run([
        args.clang, "--target=wasm32", "-O3", "-flto", "-ffreestanding", "-fno-builtin",
        "-nostdlib", "-DNO_LIBC", "-Dmain=encoder_main", "-I", platform / "windows" / "include",
        "-Wl,--no-entry,--export=prepare,--export=encode,--export-memory,--strip-all",
        "-Wl,-z,stack-size=2097152,--max-memory=536870912",
        platform / "nolibc.c", platform / "wasm" / "encoder.c", *sources, "-o", output,
    ], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
