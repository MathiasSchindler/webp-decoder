#!/usr/bin/env python3
"""Compare valid lossy WebP encodes at fixed byte budgets on the Commons corpus."""

import argparse
from array import array
import csv
from importlib.metadata import version
from dataclasses import dataclass
import io
import json
import math
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile
import time

from ppm_to_png import read_ppm_p6, write_png_rgb
from prepare_commons_corpus import ROOT, SPLITS, corpus_paths, sha256_file
from smoke_platform import check_ppm, require


@dataclass(frozen=True)
class Variant:
    name: str
    encoder: str
    flags: tuple
    reference: bool = False

    def command(self, q, source, output, profile=False):
        opts = ["-q" if self.reference else "--q", str(q), *self.flags]
        if self.reference:
            return [self.encoder, *opts, source, "-o", output]
        return [self.encoder, *(["--profile"] if profile else []), *opts, source, output]


def executable(value):
    found = shutil.which(os.fspath(value))
    require(found, f"executable not found: {value}")
    return str(Path(found).resolve())


def run(command, timeout, allowed=(0,)):
    result = subprocess.run(command, capture_output=True, timeout=timeout)
    if result.returncode not in allowed:
        raise RuntimeError(f"{command}: exit {result.returncode}: "
                           f"{(result.stderr or result.stdout).decode(errors='replace').strip()}")
    return result


def inputs(split, corpus, edges):
    manifest_path, default_dir = corpus_paths(split)
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    corpus = (corpus or default_dir).resolve()
    provenance = json.loads((corpus / "provenance.json").read_text(encoding="utf-8"))
    require(provenance["source_manifest_sha256"] == sha256_file(manifest_path),
            f"{corpus}: stale provenance; prepare the {split} split again")
    hashes = {entry["path"]: entry["sha256"] for entry in provenance["outputs"]}
    require(set(edges) <= set(manifest["long_edges"]), "requested edge is not in the Commons recipe")
    for source in manifest["sources"]:
        for edge in edges:
            name = f"prepared/{source['id']}-le{edge}.png"
            path = corpus / name
            digest = sha256_file(path)
            require(hashes.get(name) == digest, f"{path}: does not match prepared PNG provenance")
            with path.open("rb") as stream:
                header = stream.read(29)
            require(len(header) == 29 and header[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR"
                    and header[24:] == b"\x08\x02\x00\x00\x00", f"{path}: expected non-interlaced RGB8 PNG")
            w, h = (int.from_bytes(header[i:i + 4], "big") for i in (16, 20))
            require(min(w, h) > 0 and max(w, h) == min(edge, max(source["width"], source["height"])),
                    f"{path}: unexpected prepared dimensions {w}x{h}")
            yield path, {"split": split, "scene": source["id"], "edge": edge,
                         "scene_group": source.get("scene_group") or source["id"],
                         "width": w, "height": h, "input_sha256": digest}


def accept_webp(path):
    data = path.read_bytes()
    require(data[:4] == b"RIFF" and data[8:16] == b"WEBPVP8 " and len(data) >= 30
            and int.from_bytes(data[4:8], "little") + 8 == len(data),
            f"{path}: expected a complete simple lossy WebP")
    return data


def score(text, metric):
    raw = text.decode("ascii").strip()
    if metric == "butteraugli":
        # libjxl also reports a secondary 3-norm; rank by its primary distance.
        lines = raw.splitlines()
        if len(lines) == 2 and re.fullmatch(r"3-norm:\s+\S+", lines[1]):
            raw = lines[0]
    # ImageMagick can append the normalized error in parentheses.
    match = re.fullmatch(r"(\S+)(?:\s+\([^()]*\))?", raw)
    require(match, f"{metric}: expected a scalar score, got {raw!r}")
    value = float(match[1])
    require(math.isfinite(value) or (metric == "psnr_rgb_db" and value == math.inf),
            f"{metric}: invalid score {value}")
    return value


def butteraugli_scores(text):
    result = {"butteraugli": score(text, "butteraugli")}
    lines = text.strip().splitlines()
    if len(lines) == 2:
        norm = score(lines[1].split(b":", 1)[1], "butteraugli_3norm")
        require(norm >= 0, "negative Butteraugli 3-norm")
        result["butteraugli_3norm"] = norm
    return result


def direction(metric):
    return -1 if metric.startswith("butteraugli") else 1


def budget_winners(samples, budget, metric):
    feasible = [row for row in samples if row["bytes"] <= budget]
    sign = direction(metric)
    return max(feasible, key=lambda row: (sign * row[metric], -row["bytes"], -row["q"]), default=None)


def refinement_qualities(samples, budgets, metric, radius):
    seen = {row["q"] for row in samples}
    for budget in budgets:
        closest = min(samples, key=lambda row: (abs(row["bytes"] - budget), row["q"]))
        best = budget_winners(samples, budget, metric) or closest
        for center in (closest["q"], best["q"]):
            for q in range(max(0, center - radius), min(100, center + radius) + 1):
                if q not in seen:
                    seen.add(q)
                    yield q


def frontier(samples, metric):
    sign = direction(metric)
    points = sorted((math.log(row["bytes"]), -sign * row[metric]) for row in samples
                    if math.isfinite(row[metric]))
    result = []
    for rate, negative_score in points:
        if not result or (rate > result[-1][0] and -negative_score > result[-1][1]):
            result.append((rate, -negative_score))
    return result


def curve_difference(a, b):
    if len(a) < 2 or len(b) < 2:
        return None, None, None
    lo, hi = max(a[0][0], b[0][0]), min(a[-1][0], b[-1][0])
    if hi <= lo:
        return None, None, None
    xs = sorted({lo, hi} | {x for x, _ in a + b if lo < x < hi})

    def interpolate(points, x):
        for (x0, y0), (x1, y1) in zip(points, points[1:]):
            if x0 <= x <= x1:
                return y0 + (y1 - y0) * (x - x0) / (x1 - x0)
        raise ValueError(f"{x} outside measured interval")

    gaps = [interpolate(b, x) - interpolate(a, x) for x in xs]
    return (sum((x1 - x0) * (g0 + g1) / 2 for x0, x1, g0, g1
                in zip(xs, xs[1:], gaps, gaps[1:])) / (hi - lo), lo, hi)


def report_curves(samples, image, variants, metrics):
    for metric in metrics:
        sign = direction(metric)

        def curves(name):
            rows = [r for r in samples if r["variant"] == name]
            points = frontier(rows, metric)
            timings = {}
            for row in rows:
                key = math.log(row["bytes"]), sign * row[metric]
                timings.setdefault(key, []).append(row["encode_median_ns"])
            return points, [(y, math.log(statistics.median(timings[x, y]))) for x, y in points]

        base, base_time = curves("ours")
        for v in variants:
            if v.name == "ours":
                continue
            trial, trial_time = curves(v.name)
            delta, rate_lo, rate_hi = curve_difference(base, trial)
            rate, score_lo, score_hi = curve_difference([(y, x) for x, y in base], [(y, x) for x, y in trial])
            elapsed, _, _ = curve_difference(base_time, trial_time)
            yield {**image, "baseline": "ours", "variant": v.name, "metric": metric,
                   "score_delta": None if delta is None else sign * delta,
                   "rate_lo_bytes": None if rate_lo is None else math.exp(rate_lo),
                   "rate_hi_bytes": None if rate_hi is None else math.exp(rate_hi),
                   "bytes_delta_pct": None if rate is None else 100 * math.expm1(rate),
                   "matched_score_time_ratio": None if elapsed is None else math.exp(elapsed),
                   "score_lo": None if score_lo is None else min(sign * score_lo, sign * score_hi),
                   "score_hi": None if score_hi is None else max(sign * score_lo, sign * score_hi),
                   "status": "ok" if delta is not None and rate is not None else "partial" if
                   delta is not None or rate is not None else "no-overlap"}


def report_budgets(samples, image, variants, budgets, metric, metrics=()):
    by_variant = {v.name: [row for row in samples if row["variant"] == v.name] for v in variants}
    by_variant["ours-envelope"] = [row for v in variants if not v.reference and v.name != "previous"
                                   for row in by_variant[v.name]]
    for bpp in budgets:
        budget = int(image["width"] * image["height"] * bpp / 8)
        require(budget > 0, f"{bpp} bpp rounds to an empty byte budget")
        for name, candidates in by_variant.items():
            winner = budget_winners(candidates, budget, metric)
            row = {**image, "selection": name, "budget_bpp": bpp, "budget_bytes": budget,
                   "metric": metric, "status": "ok" if winner else "unreachable",
                   "sample_count": len(candidates),
                   "grid_encode_ns": sum(item["encode_median_ns"] for item in candidates),
                   "winner_variant": None, "q": None, "bytes": None, "utilization": None,
                   "score": None, "encode_median_ns": None}
            if winner:
                row.update(winner_variant=winner["variant"], q=winner["q"], bytes=winner["bytes"],
                           utilization=winner["bytes"] / budget, score=winner[metric],
                           encode_median_ns=winner["encode_median_ns"])
                row.update({key: winner[key] for key in metrics})
            yield row


def distance_map(path, width, height):
    header = f"Pf\n{width} {height}\n-1.0\n".encode()
    data = path.read_bytes()
    require(data.startswith(header) and len(data) == len(header) + 4 * width * height,
            f"{path}: expected a little-endian grayscale Butteraugli PFM at {width}x{height}")
    values = array("f", data[len(header):])
    if sys.byteorder != "little":
        values.byteswap()
    require(all(0 <= v < math.inf for v in values), f"{path}: invalid distance")
    return values


def hotspot(values, baseline, width, height):
    peak = values.index(max(values))
    row, x = divmod(peak, width)
    y = height - 1 - row  # PFM stores the bottom scanline first.
    left, top = x & ~15, y & ~15
    block = [(height - 1 - j) * width + i for j in range(top, min(top + 16, height))
             for i in range(left, min(left + 16, width))]
    return {"peak_x": x, "peak_y": y, "baseline_at_peak": baseline[peak],
            "peak_mb_delta": statistics.mean(values[k] - baseline[k] for k in block)}


REGIONS = ("butteraugli_p99", "butteraugli_p999", "butteraugli_worst8",
           "butteraugli_worst16", "butteraugli_worst32")


def regions(values, width, height, baseline=None):
    import numpy as np
    pixels = np.asarray(values).reshape(height, width)
    n = pixels.size
    ranks = [n - 1 - n // 100, n - 1 - n // 1000]
    tails = np.partition(pixels.ravel(), ranks)
    result = {key: float(tails[i]) for key, i in zip(REGIONS, ranks)}
    # Summed areas cover every window, including those straddling VP8 boundaries.
    sums = np.pad(pixels.cumsum(0, dtype=np.float64).cumsum(1), ((1, 0), (1, 0)))
    for size in (8, 16, 32):
        h, w = min(size, height), min(size, width)
        windows = sums[h:, w:] - sums[:-h, w:] - sums[h:, :-w] + sums[:-h, :-w]
        result[f"butteraugli_worst{size}"] = float(windows.max()) / (w * h)
    if baseline is not None:
        delta = pixels - np.asarray(baseline).reshape(height, width)
        result.update(worse_area_pct=100 * float(np.mean(delta > .35)),
                      better_area_pct=100 * float(np.mean(delta < -.35)))
    return result


def offline_metrics(args):
    if not (args.cvvdp or args.iw_ssim):
        return None
    import torch
    torch.set_num_threads(min(4, os.cpu_count() or 1))
    if args.cvvdp:
        import pycvvdp
        model = pycvvdp.cvvdp(display_name=args.display, device=torch.device("cpu"), quiet=True)
    if args.iw_ssim:
        from piq import information_weighted_ssim

    @torch.no_grad()
    def evaluate(reference, decoded, width, height):
        def tensor(pixels):
            raw = torch.frombuffer(bytearray(pixels), dtype=torch.uint8)
            return raw.reshape(1, height, width, 3).permute(0, 3, 1, 2).float() / 255

        test, original = tensor(decoded), tensor(reference)
        result = {}
        if args.cvvdp:
            result["cvvdp"] = model.predict(test, original, dim_order="BCHW")[0].item()
        if args.iw_ssim:
            result["iw_ssim"] = information_weighted_ssim(test, original).item()
        for key, value in result.items():
            require(math.isfinite(value), f"{key}: non-finite metric result")
        return result

    return evaluate


def measure_image(path, image, variants, tools, args, scratch, rank_metric, evaluate=None):
    reference = scratch / "reference.ppm"
    decoded = scratch / "decoded.ppm"
    decoded_png = scratch / "decoded.png"
    width, height = image["width"], image["height"]
    run([tools["magick"], path, "-depth", "8", reference], args.timeout)
    rw, rh, source = read_ppm_p6(reference)
    require((rw, rh) == (width, height), f"{path}: reference dimensions changed")
    files = {v.name: scratch / f"{v.name}.webp" for v in variants}
    for v in variants:
        run(v.command(args.q[0], path, files[v.name]), args.timeout)
    grid_samples = []
    grid_count = len(args.q)
    tasks = [(q, variants) for q in args.q]
    budget_bytes = [int(width * height * bpp / 8) for bpp in args.bpp]
    for index, (q, active) in enumerate(tasks):
        timings = {v.name: [] for v in active}
        hashes = {}
        for i in range(args.runs):
            offset = i % len(active)
            for v in active[offset:] + active[:offset]:
                output = files[v.name]
                output.unlink(missing_ok=True)
                start = time.perf_counter_ns()
                run(v.command(q, path, output), args.timeout)
                timings[v.name].append(time.perf_counter_ns() - start)
                digest = sha256_file(output)
                require(hashes.setdefault(v.name, digest) == digest, f"{path}: {v.name} q{q} is not deterministic")
        for v in active:
            output = files[v.name]
            data = accept_webp(output)
            run([tools["dwebp"], "-quiet", output, "-ppm", "-o", decoded], args.timeout)
            rgb = decoded.read_bytes()
            header = check_ppm(rgb, width, height, output)
            ours = run([tools["decoder"], "-ppm-stream", output], args.timeout).stdout
            require(ours == rgb, f"{path}: {v.name} q{q} disagrees with dwebp")
            measured = {"psnr_rgb_db": score(run(
                [tools["magick"], "compare", "-precision", "12", "-metric", "PSNR",
                 reference, decoded, "null:"], args.timeout, allowed=(0, 1)).stderr, "psnr_rgb_db")}
            if "butteraugli" in tools or "ssimulacra2" in tools:
                write_png_rgb(decoded_png, width, height, rgb[len(header):])
                for metric in ("butteraugli", "ssimulacra2"):
                    if metric in tools:
                        command = [tools[metric], path, decoded_png]
                        if metric == "butteraugli" and (args.hotspots or args.regions):
                            pfm = scratch / "distance.pfm"
                            pfm.unlink(missing_ok=True)
                            command.extend(["--rawdistmap", pfm])
                        text = run(command, args.timeout).stdout
                        if metric == "butteraugli":
                            measured.update(butteraugli_scores(text))
                            require(args.rank != "butteraugli_3norm" or args.rank in measured,
                                    "this Butteraugli executable did not report a 3-norm")
                        else:
                            measured[metric] = score(text, metric)
                        if metric == "butteraugli" and (args.hotspots or args.regions):
                            values = distance_map(pfm, width, height)
                            if args.hotspots:
                                if v.name == "ours":
                                    baseline = values
                                measured.update(hotspot(values, baseline, width, height))
                            if args.regions:
                                measured.update(regions(values, width, height, baseline if args.hotspots else None))
            if evaluate:
                measured.update(evaluate(source, rgb[len(header):], width, height))
            profile = []
            if args.profile and not v.reference:
                result = run(v.command(q, path, output, profile=True), args.timeout)
                require(output.read_bytes() == data, f"{path}: profiling changed {v.name} q{q} output")
                reader = csv.DictReader(io.StringIO(result.stderr.decode("ascii")))
                require(reader.fieldnames == ["metric", "unit", "value"], "unexpected encoder profile format")
                profile = list(reader)
                require(profile and all(row["unit"] in ("ns", "count") and int(row["value"]) >= 0
                                        for row in profile), "invalid encoder profile")
            ns = timings[v.name]
            row = {**image, "variant": v.name, "q": q, "bytes": len(data),
                    "bpp": 8 * len(data) / (width * height), "webp_sha256": hashes[v.name],
                    "encode_median_ns": int(statistics.median(ns)), "encode_min_ns": min(ns),
                    "encode_max_ns": max(ns), "phase": "grid" if index < grid_count else "refine", **measured}
            if index < grid_count:
                grid_samples.append(row)
            yield row, profile
        if index + 1 == grid_count and args.refine_radius:
            probes = {}
            for v in variants:
                own = [r for r in grid_samples if r["variant"] == v.name]
                for probe in refinement_qualities(own, budget_bytes, rank_metric, args.refine_radius):
                    probes.setdefault(probe, []).append(v)
            tasks.extend(sorted(probes.items()))


def write_csv(path, rows):
    fields = dict.fromkeys(key for row in rows for key in row)
    with path.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def save_winners(path, selected, samples, variants, scratch, timeout):
    configs = {variant.name: variant for variant in variants}
    hashes = {(row["variant"], row["q"]): row["webp_sha256"] for row in samples}
    dest = scratch / "winners" / path.stem
    for i, row in enumerate(selected):
        if row["status"] != "ok":
            continue
        dest.mkdir(parents=True, exist_ok=True)
        name, q = row["winner_variant"], row["q"]
        output = dest / f"{i:02d}-{row['selection']}.webp"
        run(configs[name].command(q, path, output), timeout)
        require(output.stat().st_size <= row["budget_bytes"] and sha256_file(output) == hashes[name, q],
                f"{path}: selected candidate changed on replay")
        row["winner_file"] = output.relative_to(scratch).as_posix()


def benchmark(args):
    require(not args.regions or args.butteraugli, "--regions needs --butteraugli")
    require(not args.hotspots or (args.butteraugli and not args.refine_radius),
            "--hotspots needs --butteraugli and a shared grid (--refine-radius 0)")
    require(not args.out_dir.exists(), "use a new --out-dir to avoid overwriting a run")
    require(len(set(args.q)) == len(args.q) and all(0 <= q <= 100 for q in args.q),
            "quality values must be distinct integers from 0 to 100")
    require(len(set(args.edges)) == len(args.edges), "edge values must be distinct")
    require(0 <= args.refine_radius <= 10, "--refine-radius must be from 0 to 10")
    require(all(math.isfinite(bpp) and bpp > 0 for bpp in args.bpp), "bpp budgets must be positive and finite")
    require(math.isfinite(args.timeout) and args.timeout > 0 and args.runs > 0, "positive --runs and --timeout required")
    tools = {name: executable(getattr(args, name)) for name in
             ("encoder", "baseline_encoder", "decoder", "magick", "cwebp", "dwebp", "butteraugli", "ssimulacra2")
             if getattr(args, name)}
    variants = [Variant("ours", tools["encoder"], ())]
    if "baseline_encoder" in tools:
        variants.append(Variant("previous", tools["baseline_encoder"], ()))
    for setting in args.variant:
        name, sep, options = setting.partition("=")
        require(sep and re.fullmatch(r"[a-z0-9][a-z0-9_-]*", name), "use --variant NAME='FLAGS'")
        require(name not in {v.name for v in variants} | {"previous", "cwebp", "cwebp-sharp", "ours-envelope"},
                f"duplicate or reserved variant name: {name}")
        flags = tuple(shlex.split(options))
        require(flags and "--q" not in flags and "--profile" not in flags, "variants must not set --q or --profile")
        variants.append(Variant(name, tools["encoder"], flags))
    for method in dict.fromkeys(args.reference_methods):
        if method != 4:
            name = f"cwebp-m{method}"
            require(all(v.name != name for v in variants), f"duplicate variant: {name}")
            variants.append(Variant(name, tools["cwebp"], ("-quiet", "-m", str(method), "-metadata", "none"), True))
    flags = ("-quiet", "-m", "4", "-metadata", "none")
    variants.append(Variant("cwebp", tools["cwebp"], flags, True))
    if args.sharp_reference:
        variants.append(Variant("cwebp-sharp", tools["cwebp"], (*flags, "-sharp_yuv"), True))
    metrics = ["psnr_rgb_db", *(name for name in ("butteraugli", "ssimulacra2") if name in tools)]
    metric = args.rank or metrics[-1]
    optional = [key for key in ("cvvdp", "iw_ssim") if getattr(args, key)]
    metrics.extend(optional)
    if args.regions:
        metrics.extend(REGIONS)
    require(metric in metrics or (metric == "butteraugli_3norm" and args.butteraugli),
            f"{metric}: enable this metric before selecting it")
    evaluate = offline_metrics(args)
    packages = (["numpy"] if args.regions or optional else []) + (["torch"] if optional else [])
    versions = {pkg: version(pkg) for pkg in packages + ["piq" if k == "iw_ssim" else k for k in optional]}
    photos = list(inputs(args.split, args.corpus_dir, args.edges))
    if args.scene:
        missing = set(args.scene) - {image["scene"] for _, image in photos}
        require(not missing, f"unknown scenes in {args.split}: {sorted(missing)}")
        photos = [(path, image) for path, image in photos if image["scene"] in args.scene]
    raw_rows, selected, curves, profiles = [], [], [], []
    with tempfile.TemporaryDirectory(prefix="webp-encoder-") as directory:
        scratch = Path(directory)
        for path, image in photos:
            rows = []
            for row, profile in measure_image(path, image, variants, tools, args, scratch, metric, evaluate):
                rows.append(row)
                profiles.extend({**image, "variant": row["variant"], "q": row["q"], **r} for r in profile)
            if not raw_rows and "butteraugli_3norm" in rows[0]:
                metrics.append("butteraugli_3norm")
            require(all(("butteraugli_3norm" in row) == ("butteraugli_3norm" in metrics) for row in rows),
                    "inconsistent Butteraugli 3-norm output")
            raw_rows.extend(rows)
            image_winners = list(report_budgets(rows, image, variants, args.bpp, metric, metrics))
            if args.keep_winners:
                save_winners(path, image_winners, rows, variants, scratch, args.timeout)
            selected.extend(image_winners)
            curves.extend(report_curves(rows, image, variants, metrics))
            print(f"{path.name}: verified {len(rows)} encodes", flush=True)
        args.out_dir.mkdir(parents=True)
        if (scratch / "winners").exists():
            shutil.move(scratch / "winners", args.out_dir / "winners")
    write_csv(args.out_dir / "samples.csv", raw_rows)
    write_csv(args.out_dir / "budgets.csv", selected)
    write_csv(args.out_dir / "curves.csv", curves)
    if profiles:
        write_csv(args.out_dir / "profile.csv", profiles)
    manifest, _ = corpus_paths(args.split)
    metadata = {
        "host": {"platform": platform.platform(), "machine": platform.machine()},
        "split": args.split, "source_manifest_sha256": sha256_file(manifest),
        "scenes": sorted({image["scene"] for _, image in photos}),
        "tools": {name: {"path": path, "sha256": sha256_file(Path(path))} for name, path in tools.items()},
        "variants": [vars(v) for v in variants], "qualities": args.q, "budgets_bpp": args.bpp,
        "edges": args.edges, "runs": args.runs, "timeout_seconds": args.timeout,
        "metrics": metrics, "rank_metric": metric, "profile": args.profile, "hotspots": args.hotspots,
        "regions": args.regions, "packages": versions, "cvvdp_display": args.display if args.cvvdp else None,
        "refine_radius": args.refine_radius, "keep_winners": args.keep_winners,
    }
    (args.out_dir / "run.json").write_text(json.dumps(metadata, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {len(raw_rows)} samples and {len(selected)} budget rows to {args.out_dir}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    build = ROOT / "build"
    suffix = ""
    if os.name == "nt":
        build /= "windows-arm64"
        suffix = ".exe"
    for name in ("encoder", "decoder"):
        parser.add_argument(f"--{name}", default=build / (name + suffix))
    parser.add_argument("--baseline-encoder", help="also measure another native build with default settings")
    for name in ("magick", "cwebp", "dwebp"):
        parser.add_argument(f"--{name}", default=name)
    parser.add_argument("--butteraugli", help="path to a PNG-pair Butteraugli CLI (lower is better)")
    parser.add_argument("--hotspots", action="store_true", help="compare Butteraugli peak blocks to ours at equal q")
    parser.add_argument("--regions", action="store_true", help="measure BA tails and worst sliding windows (NumPy)")
    parser.add_argument("--cvvdp", action="store_true", help="measure ColorVideoVDP on CPU (cvvdp)")
    parser.add_argument("--display", default="standard_fhd", help="ColorVideoVDP display profile")
    parser.add_argument("--iw-ssim", action="store_true", help="measure IW-SSIM on CPU (piq)")
    parser.add_argument("--ssimulacra2", help="path to a PNG-pair SSIMULACRA2 CLI (higher is better)")
    parser.add_argument("--rank", choices=("psnr_rgb_db", "butteraugli", "butteraugli_3norm",
                                          "ssimulacra2", "cvvdp", "iw_ssim", *REGIONS))
    parser.add_argument("--sharp-reference", action="store_true", help="also measure cwebp -sharp_yuv")
    parser.add_argument("--variant", action="append", default=[], metavar="NAME=FLAGS")
    parser.add_argument("--reference-methods", type=int, nargs="+", choices=range(7), default=[4],
                        help="additional cwebp methods; method 4 is always included")
    parser.add_argument("--split", choices=SPLITS, default="tuning")
    parser.add_argument("--scene", action="append", help="restrict to this scene ID (repeatable)")
    parser.add_argument("--corpus-dir", type=Path, help="override the selected split's prepared directory")
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--edges", type=int, nargs="+", default=[896])
    parser.add_argument("--q", type=int, nargs="+", default=[25, 40, 55, 70, 85])
    parser.add_argument("--bpp", type=float, nargs="+", default=[0.35, 0.65, 1.2])
    parser.add_argument("--refine-radius", type=int, default=0,
                        help="also test nearby quality values around the best and closest samples per cap")
    parser.add_argument("--keep-winners", action="store_true", help="save byte-verified winning WebP files")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--timeout", type=float, default=30, help="timeout in seconds for each subprocess")
    parser.add_argument("--profile", action="store_true", help="run a separate profiled encode per local sample")
    try:
        benchmark(parser.parse_args())
    except (OSError, ValueError, KeyError, ImportError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"error: {error}\n")


if __name__ == "__main__":
    main()
