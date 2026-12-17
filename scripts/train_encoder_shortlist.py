#!/usr/bin/env python3
"""Fit the integer SATD-gap shortlist on tuning scenes; report evaluation separately."""

import argparse
import csv
import io
import json
import math
import os
from pathlib import Path
import subprocess
import tempfile

from benchmark_encoder import executable, inputs, run, write_csv
from prepare_commons_corpus import ROOT, sha256_file
from smoke_platform import require


def decisions(satd, qindex, gap):
    ranked = sorted(range(10), key=lambda m: (satd[m], m))
    if qindex < 12:
        return ranked
    if gap is None:
        return ranked[:6]
    best = satd[ranked[0]]
    limit = best + (best + 32) * gap // 100
    return [mode for i, mode in enumerate(ranked) if i < 2 or satd[mode] <= limit]


def summarize(traces, gap):
    misses = total = regret = trials = 0
    for qindex, satd, costs in traces:
        shortlist = decisions(satd, qindex, gap)
        optimal = min(costs)
        loss = min(costs[m] for m in shortlist) - optimal
        misses += loss != 0
        regret += loss
        trials += len(shortlist)
        total += 1
    require(total, "empty trace")
    return {"blocks": total, "recall": 1 - misses / total, "mean_cost_regret": regret / total,
            "mean_candidates": trials / total}


def collect(encoder, split, corpus_dir, edges, qualities, timeout, work):
    records, raw = {}, []
    out = work / "last.webp"
    expected = ["pass", "mb", "block", "qindex", *(f"satd{i}" for i in range(10)),
                *(f"cost{i}" for i in range(10))]
    for photo, image in inputs(split, corpus_dir, edges):
        takes = records.setdefault(image["scene"], [])
        for q in qualities:
            result = run([encoder, "--q", str(q), "--rdo-trace", photo, out], timeout)
            reader = csv.reader(io.StringIO(result.stderr.decode("ascii")), strict=True)
            require(next(reader, None) == expected, f"{photo}: invalid RDO trace header")
            for row in reader:
                require(len(row) == len(expected), f"{photo}: invalid RDO trace row")
                values = list(map(int, row))
                require(min(values) >= 0 and values[0] in (1, 2) and values[2] < 16 and values[3] <= 127,
                        f"{photo}: invalid RDO trace values")
                takes.append((values[3], values[4:14], values[14:24]))
                raw.append({**image, "q": q, **dict(zip(expected, values))})
        require(takes, f"{photo}: no RDO trace records")
    return records, raw


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = ROOT / "build" / ("windows-arm64/encoder.exe" if os.name == "nt" else "encoder")
    parser.add_argument("--encoder", default=default)
    parser.add_argument("--tuning-dir", type=Path)
    parser.add_argument("--evaluation-dir", type=Path)
    parser.add_argument("--out-dir", type=Path, required=True)
    parser.add_argument("--edges", type=int, nargs="+", default=[896])
    parser.add_argument("--q", type=int, nargs="+", default=[35, 55, 75])
    parser.add_argument("--timeout", type=float, default=30)
    args = parser.parse_args()
    try:
        require(not args.out_dir.exists(), "use a new --out-dir")
        require(math.isfinite(args.timeout) and args.timeout > 0, "positive finite --timeout required")
        require(len(set(args.q)) == len(args.q) and all(0 <= q <= 100 for q in args.q),
                "quality values must be distinct integers from 0 to 100")
        require(len(set(args.edges)) == len(args.edges), "edge values must be distinct")
        encoder = executable(args.encoder)
        with tempfile.TemporaryDirectory(prefix="webp-shortlist-") as work:
            tuning, raw_tuning = collect(encoder, "tuning", args.tuning_dir, args.edges, args.q,
                                         args.timeout, Path(work))
            fit = [row for scene in tuning.values() for row in scene]
            models = [(gap, summarize(fit, gap)) for gap in (5, 10, 15, 20, 30, 40, 60, 80, 120, 160, 200)]
            fixed = summarize(fit, None)
            qualifying = [(gap, row) for gap, row in models if row["recall"] >= fixed["recall"]]
            gap = min(qualifying, key=lambda item: (item[1]["mean_candidates"], item[0]))[0] if qualifying else None
            evaluation, raw_evaluation = collect(encoder, "evaluation", args.evaluation_dir, args.edges, args.q,
                                                  args.timeout, Path(work))
        require(not set(tuning) & set(evaluation), "tuning and evaluation scenes overlap")
        summary = {
            "encoder_sha256": sha256_file(Path(encoder)), "gap_pct": gap, "tuning_fixed6": fixed,
            "tuning_models": dict(models), "qualification": "tuning recall at least fixed-six recall",
            "evaluation": {scene: {"fitted": summarize(trace, gap) if gap is not None else None,
                                   "fixed6": summarize(trace, None)} for scene, trace in evaluation.items()},
        }
        args.out_dir.mkdir(parents=True)
        write_csv(args.out_dir / "trace.csv", raw_tuning + raw_evaluation)
        (args.out_dir / "fit.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        print(f"Fitted gap: {gap if gap is not None else 'none met tuning recall'}; "
              f"{len(raw_tuning)} tuning and {len(raw_evaluation)} evaluation blocks")
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"error: {error}\n")


if __name__ == "__main__":
    main()
