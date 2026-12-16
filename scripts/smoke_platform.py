#!/usr/bin/env python3
"""Exercise the production CLIs without a reference executable."""

import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import zlib


ROOT = Path(__file__).resolve().parents[1]


def run(executable, *args, status=0):
    command = [executable, *args]
    result = subprocess.run(command, capture_output=True, timeout=20)
    if result.returncode != status:
        raise RuntimeError(f"{command}: expected exit {status}, got {result.returncode}: {result.stderr!r}")
    return result.stdout, result.stderr


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def read_rgb_png(path, width, height):
    data = path.read_bytes()
    require(data[:8] == b"\x89PNG\r\n\x1a\n", "invalid PNG signature")
    offset = 8
    compressed = bytearray()
    while offset < len(data):
        size = int.from_bytes(data[offset:offset + 4], "big")
        kind = data[offset + 4:offset + 8]
        body = data[offset + 8:offset + 8 + size]
        offset += size + 12
        crc = int.from_bytes(data[offset - 4:offset], "big")
        require(zlib.crc32(body, zlib.crc32(kind)) == crc, f"invalid {kind!r} CRC")
        if kind == b"IHDR":
            expected = width.to_bytes(4, "big") + height.to_bytes(4, "big") + b"\x08\x02\x00\x00\x00"
            require(body == expected, "wrong PNG dimensions or format")
        elif kind == b"IDAT":
            compressed.extend(body)
    raw = zlib.decompress(compressed)
    row_size = 1 + width * 3
    require(len(raw) == height * row_size, "wrong decompressed PNG size")
    rows = (raw[i:i + row_size] for i in range(0, len(raw), row_size))
    rgb = bytearray()
    for row in rows:
        require(row[0] == 0, "expected unfiltered scanlines from the PNG writer")
        rgb.extend(row[1:])
    return rgb


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = ROOT / "build"
    if os.name == "nt":
        default /= "windows-arm64"
    parser.add_argument("--build-dir", type=Path, default=default)
    args = parser.parse_args()
    suffix = ".exe" if os.name == "nt" else ""
    decoder = (args.build_dir / f"decoder{suffix}").resolve()
    encoder = (args.build_dir / f"encoder{suffix}").resolve()
    fixture = ROOT / "images" / "synthetic" / "generated" / "webp" / "gen_checker_129x129_q90.webp"
    width = height = 129
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    with tempfile.TemporaryDirectory(prefix="webp smoke ") as directory:
        scratch = Path(directory)
        input_path = scratch / "b\u00f6undary image.webp"
        input_path.write_bytes(fixture.read_bytes())
        ppm_path, png_path, yuv_path = (scratch / name for name in ("decoded.ppm", "d\u00e9coded.png", "out.i420"))
        run(decoder, "-ppm", input_path, ppm_path)
        ppm = ppm_path.read_bytes()
        require(ppm.startswith(header) and len(ppm) == len(header) + 3 * width * height, "wrong PPM dimensions")
        streamed, _ = run(decoder, "-ppm-stream", input_path)
        require(streamed == ppm, "streaming and normal PPM differ")
        if os.name == "nt":
            _, diagnostic = run(decoder, "-ppm-worker", input_path, status=2)
            require(b"not supported" in diagnostic, "missing worker availability diagnostic")
        else:
            worker, _ = run(decoder, "-ppm-worker", input_path)
            require(worker == ppm, "worker and normal PPM differ")

        run(decoder, "-png", input_path, png_path)
        require(read_rgb_png(png_path, width, height) == ppm[len(header):], "PNG and PPM RGB bytes differ")
        for mode in ("-yuv", "-yuvf"):
            run(decoder, mode, input_path, yuv_path)
            yuv_size = width * height + 2 * ((width + 1) // 2) * ((height + 1) // 2)
            require(yuv_path.stat().st_size == yuv_size, f"wrong visible I420 size for {mode}")

        encoded = scratch / "r\u00e9encoded.webp"
        run(encoder, "--bpred-rdo-lambda-mul", "5000000010", png_path, encoded, status=2)
        run(encoder, "--loopfilter", png_path, encoded)
        run(decoder, "-png", encoded, png_path)
        read_rgb_png(png_path, width, height)
        _, diagnostic = run(decoder, "-info", scratch / "missing.webp", status=1)
        require(b"cannot open/map" in diagnostic, "missing input diagnostic")
    print("Platform smoke test passed")


if __name__ == "__main__":
    main()
