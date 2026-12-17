#!/usr/bin/env python3
"""Screen encoder trials against a baseline in one benchmark_encoder run."""

import argparse
from collections import defaultdict
import csv
import json
import math
from pathlib import Path
import random
import statistics

from benchmark_encoder import curve_difference, direction, frontier, require, write_csv


def scene_intervals(groups):
    # Each original gets one vote, regardless of its number of resized inputs.
    values = [statistics.mean(groups[name]) for name in sorted(groups)]
    result = {"scenes": len(values)}
    if not values:
        return result
    result.update(mean=statistics.mean(values), median=statistics.median(values),
                  minimum=min(values), maximum=max(values))
    if len(values) > 1:
        rng = random.Random(37)
        means = sorted(sum(rng.choices(values, k=len(values))) / len(values) for _ in range(5000))
        result.update(ci_low=means[125], ci_high=means[4874])
    return result


PRIMARY = ("ssimulacra2", "butteraugli_3norm")


def verdict(stats, actual, regional, peaks):
    if any(stats.get(k, {}).get("scenes", 0) < 6 for k in PRIMARY):
        return "insufficient-evidence"
    if stats["ssimulacra2"]["ci_high"] < 0 and stats["butteraugli_3norm"]["ci_low"] > 0:
        return "regression"
    if regional:
        return "regional-review"
    if peaks:
        return "peak-review"
    if stats["ssimulacra2"]["ci_low"] <= 0 or stats["butteraugli_3norm"]["ci_high"] >= 0:
        return "inconclusive"
    if "butteraugli_worst16" not in stats or any(actual[k]["scenes"] < 6 for k in PRIMARY):
        return "insufficient-coverage"
    if any(direction(k) * actual[k]["mean"] < 0 for k in PRIMARY):
        return "metric-disagreement"
    if any(stats[k].get("ci_high", 0) < 0 for k in ("iw_ssim", "cvvdp") if k in stats):
        return "metric-disagreement"
    return "candidate"


def compare(inputs, baseline, variant, metrics):
    curves = {key: defaultdict(list) for key in metrics}
    actual = {key: defaultdict(list) for key in metrics}
    matches = []
    changed = set()
    for digest, variants in inputs.items():
        base, trial = variants[baseline], variants[variant]
        require(base and trial, f"{digest}: missing {baseline} or {variant}")
        image = base[0]
        group = image["scene_group"]
        grid = [row for row in base if row["phase"] == "grid"]
        own = {row["q"]: row for row in trial if row["phase"] == "grid"}
        require(grid and {row["q"] for row in grid} == set(own), f"{digest}: incomplete quality grid")
        if all(row["webp_sha256"] == own[row["q"]]["webp_sha256"] for row in grid):
            continue
        changed.add(group)
        for key in metrics:
            delta, _, _ = curve_difference(frontier(base, key), frontier(trial, key))
            if delta is not None:
                curves[key][group].append(direction(key) * delta)
        image_deltas = defaultdict(list)
        for row in grid:
            near = min(trial, key=lambda t: (abs(t["bytes"] - row["bytes"]), abs(t["q"] - row["q"]), t["q"]))
            gap = near["bytes"] - row["bytes"]
            matched = abs(gap) * 100 <= row["bytes"]
            out = {k: image[k] for k in ("scene", "scene_group", "edge", "input_sha256")}
            out.update(baseline=baseline, variant=variant, base_q=row["q"], trial_q=near["q"],
                       base_bytes=row["bytes"], trial_bytes=near["bytes"], gap_pct=100 * gap / row["bytes"],
                       matched=matched)
            if matched:
                for key in metrics:
                    if math.isfinite(near[key]) and math.isfinite(row[key]):
                        out[key] = near[key] - row[key]
                        image_deltas[key].append(out[key])
            matches.append(out)
        for key, deltas in image_deltas.items():
            actual[key][group].append(statistics.mean(deltas))
    stats = {key: scene_intervals(groups) for key, groups in curves.items()}
    paired = {key: scene_intervals(groups) for key, groups in actual.items()}
    peaks = sum(row.get("butteraugli", 0) > .35 for row in matches)
    regional = sum(any(row.get(f"butteraugli_worst{s}", 0) > .35 for s in (8, 16, 32)) for row in matches)
    count = sum(row["matched"] for row in matches)
    status = verdict(stats, paired, regional, peaks)
    if status == "candidate" and count * 2 < len(matches):
        status = "insufficient-coverage"
    review = dict(baseline=baseline, variant=variant, changed_scenes=len(changed),
                  targets=len(matches), matched=count, peak_flags=peaks, regional_flags=regional, status=status)
    return review, {"curve": stats, "matched": paired}, matches


def review(run_dir, baseline, out):
    require(not out.exists(), "use a new output directory")
    metadata = json.loads((run_dir / "run.json").read_text(encoding="utf-8"))
    metrics = metadata["metrics"]
    names = [v["name"] for v in metadata["variants"]]
    require(baseline in names, f"unknown baseline: {baseline}")
    inputs = defaultdict(lambda: defaultdict(list))
    with (run_dir / "samples.csv").open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            row["scene_group"] = row.get("scene_group") or row["scene"]
            row["bytes"], row["q"] = int(row["bytes"]), int(row["q"])
            for key in metrics:
                row[key] = float(row[key])
                require(math.isfinite(row[key]) or (key == "psnr_rgb_db" and row[key] == math.inf),
                        f"invalid {key} score")
            bucket = inputs[row["input_sha256"]][row["variant"]]
            if not bucket or row["edge"] == bucket[0]["edge"]:
                bucket.append(row)
    require(inputs, "no benchmark samples")
    reviews, intervals, matches = [], [], []
    for name in names:
        if name == baseline:
            continue
        result, reports, pairs = compare(inputs, baseline, name, metrics)
        reviews.append(result)
        for method, stats in reports.items():
            intervals.extend(dict(baseline=baseline, variant=name, method=method, metric=key, **values)
                             for key, values in stats.items())
        matches.extend(pairs)
        print(name, result["status"], result["changed_scenes"], "changed scenes")
    out.mkdir(parents=True)
    write_csv(out / "review.csv", reviews)
    write_csv(out / "intervals.csv", intervals)
    if matches:
        write_csv(out / "matches.csv", matches)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run_dir", type=Path)
    parser.add_argument("--baseline", default="ours")
    parser.add_argument("--out-dir", required=True, type=Path)
    args = parser.parse_args()
    try:
        review(args.run_dir, args.baseline, args.out_dir)
    except (OSError, KeyError, ValueError, RuntimeError) as exc:
        parser.exit(1, f"error: {exc}\n")
