#!/usr/bin/env python3
"""Match a cwebp file to our size, then export aligned VP8 and RGB error maps."""

import argparse
import csv
import io
import json
import os
import math
from pathlib import Path
import re
import subprocess

from benchmark_encoder import ROOT, accept_webp, executable, inputs, read_ppm_p6, require, run, write_csv
from benchmark_encoder_exact import measure
from ppm_to_png import write_png_rgb
from prepare_commons_corpus import SPLITS


def inspect(path, tools, image, source, timeout):
    def call(tool, *args):
        return run([tools[tool], *args], timeout).stdout

    data = accept_webp(path)
    info = call("decoder", "-info", path).decode()
    oracle = call("webpinfo", "-bitstream_info", path).decode()
    for field in ("Width", "Height", "Level", "Base Q", "Total partitions", "Part. 0 length"):
        pattern = rf"(?m)^\s*{re.escape(field)}:\s*(\d+)"
        a, b = re.search(pattern, info), re.search(pattern, oracle)
        require(a and b and a[1] == b[1], f"{path}: inconsistent {field}")
    sizes = [int(n) for n in re.findall(r"(?:Part0|Token) bytes used:\s*\d+\s*/\s*(\d+)", info)]
    require(len(sizes) == 2 and sum(sizes) + 10 == int.from_bytes(data[16:20], "little"),
            f"{path}: unexpected single-partition byte totals")
    probs = call("decoder", "-dump_mb", path, "probs")
    require(len(probs) == 4 * 8 * 3 * 11, "incomplete coefficient table")
    path.with_suffix(".probs").write_bytes(probs)
    rows = list(csv.DictReader(io.StringIO(call("decoder", "-dump_mb", path, "csv").decode())))
    w, h = image["width"], image["height"]
    cols = (w + 15) // 16
    require(len(rows) == cols * ((h + 15) // 16), "incomplete macroblock grid")
    ppm = path.with_suffix(".ppm")
    call("dwebp", "-quiet", path, "-ppm", "-o", ppm)
    require(ppm.read_bytes() == call("decoder", "-ppm-stream", path), "RGB oracle mismatch")
    _, _, rgb = read_ppm_p6(ppm)
    nz = pixels = 0
    for i, row in enumerate(rows):
        require(int(row["mb"]) == i, "macroblocks out of order")
        x, y = i % cols * 16, i // cols * 16
        width, height = min(16, w - x), min(16, h - y)
        error = 0
        for line in range(y, y + height):
            start = (line * w + x) * 3
            error += sum((source[j] - rgb[j]) ** 2 for j in range(start, start + width * 3))
        row.update(origin_x=x, origin_y=y, width=width, height=height, rgb_sse=error)
        pixels += width * height
        nz += sum(int(v) for k, v in row.items() if k.startswith("nz") or k.endswith("_nz"))
    require(pixels == w * h and nz == int(re.search(r"Coeff nonzero:\s*(\d+)", info)[1]),
            "visible area or coefficient totals disagree")
    bpred = sum(r["y"] == "4" for r in rows)
    require(bpred == int(re.search(r"MB B_PRED:\s*(\d+)", info)[1]), "B_PRED count disagrees")
    write_csv(path.with_suffix(".csv"), rows)
    return dict(bytes=len(data), partition_bytes=sizes, bpred=bpred,
                macroblocks=len(rows), nonzero=nz, rgb_sse=sum(r["rgb_sse"] for r in rows))


def conversion_probe(args, tools, directory, png, source, w, h, ref_q):
    stream = run([executable(args.conversion), png], args.timeout).stdout
    size = w * h + 2 * ((w + 1) // 2) * ((h + 1) // 2)
    require(len(stream) == size + len(source), "unexpected conversion stream length")
    i420 = directory / "source.yuv"
    i420.write_bytes(stream[:size])
    rgb = stream[size:]
    write_png_rgb(directory / "uncompressed.png", w, h, rgb)
    error = sum((a - b) ** 2 for a, b in zip(rgb, source))
    results = {"conversion_sse": error, "conversion_psnr": 10 * math.log10(255**2 * len(rgb) / error) if error else None}
    for option in ("sharp", "1", "2"):
        trial = run([executable(args.conversion), png, option], args.timeout).stdout
        require(len(trial) == len(stream) and trial[:w*h] == stream[:w*h], "chroma trial changed luma or layout")
        trial_error = sum((a - b) ** 2 for a, b in zip(trial[size:], source))
        results[f"conversion_{option}_sse"] = trial_error
    require(results["conversion_2_sse"] <= results["conversion_1_sse"] <= error,
            "iterative chroma correction increased RGB error")
    uncompressed = directory / "original.ppm"
    if os.name == "nt":
        # cwebp's WIC reader supports BMP rather than PPM.
        bmp = directory / "rgb.bmp"
        run([tools["magick"], uncompressed, f"BMP3:{bmp}"], args.timeout)
        uncompressed = bmp
    routes = [("png", [png]), ("rgb", [uncompressed]), ("i420", ["-s", str(w), str(h), i420])]
    rows = []
    for iteration in range(4):
        for route, flags in routes[iteration:] + routes[:iteration]:
            out = directory / f"ref-{route}.webp"
            stats = measure([tools["cwebp"], "-quiet", "-m", "4", "-q", str(ref_q), *flags, "-o", out],
                            args.timeout)
            if iteration:
                rows.append({"route": route, "run": iteration, **stats})
            require(accept_webp(out) == (directory / "cwebp.webp").read_bytes(),
                    f"cwebp {route} input did not reproduce PNG path")
    write_csv(directory / "reference-stages.csv", rows)
    return results


def compare(args):
    tools = {k: executable(getattr(args, k)) for k in ("encoder", "decoder", "cwebp", "dwebp", "webpinfo", "magick")}
    require(not args.out_dir.exists(), "use a new output directory")
    selected = [(p, i) for p, i in inputs(args.split, None, args.edges) if i["scene"] == args.scene]
    require(selected, "scene not in split")
    for png, image in selected:
        directory = args.out_dir / png.stem
        directory.mkdir(parents=True)
        src = directory / "original.ppm"
        run([tools["magick"], png, "-depth", "8", src], args.timeout)
        w, h, source = read_ppm_p6(src)
        require((w, h) == (image["width"], image["height"]), "wrong RGB dimensions")
        ours, ref = directory / "ours.webp", directory / "cwebp.webp"
        flags = ["--photo-trial", "features"] if args.features else []
        encoded = run([tools["encoder"], "--q", str(args.q), *flags, png, ours], args.timeout)
        if args.features:
            features = list(csv.DictReader(io.StringIO(encoded.stderr.decode("ascii"))))
            require(len(features) == ((w + 15) // 16) * ((h + 15) // 16), "incomplete feature grid")
            write_csv(directory / "features.csv", features)
        target = ours.stat().st_size
        trial = directory / "trial.webp"
        best = None
        for q in range(101):
            run([tools["cwebp"], "-quiet", "-m", "4", "-metadata", "none", "-q", str(q), png, "-o", trial],
                args.timeout)
            gap = abs(trial.stat().st_size - target)
            if best is None or gap < best[0]:
                best = gap, q
                trial.replace(ref)
        trial.unlink(missing_ok=True)
        result = {**image, "our_q": args.q, "reference_q": best[1], "gap_bytes": best[0],
                  **{p.stem: inspect(p, tools, image, source, args.timeout) for p in (ours, ref)}}
        if args.conversion:
            result.update(conversion_probe(args, tools, directory, png, source, w, h, best[1]))
        (directory / "summary.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        print(result, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    build = ROOT / "build" / "windows-arm64" if os.name == "nt" else ROOT / "build"
    for name in ("decoder", "encoder"):
        parser.add_argument(f"--{name}", default=build / (name + (".exe" if os.name == "nt" else "")))
    for name in ("magick", "cwebp", "dwebp", "webpinfo"):
        parser.add_argument(f"--{name}", default=name)
    parser.add_argument("--scene", required=True)
    parser.add_argument("--features", action="store_true", help="save macroblock features in raster order")
    parser.add_argument("--conversion", help="enc_conversion executable for uncompressed RGB and I420 controls")
    parser.add_argument("--split", choices=SPLITS, default="tuning")
    parser.add_argument("--edges", nargs="+", type=int, default=[320, 896])
    parser.add_argument("--q", type=int, default=65)
    parser.add_argument("--out-dir", required=True, type=Path)
    parser.add_argument("--timeout", type=int, default=30)
    try:
        compare(parser.parse_args())
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"error: {exc}\n")
