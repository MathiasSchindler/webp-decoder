#!/usr/bin/env python3
"""Fit the integer SATD-gap shortlist on tuning scenes; report evaluation separately."""

import argparse
from collections import defaultdict
import csv
import io
import json
import math
import os
from pathlib import Path
import shlex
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


def audit_rates(rows):
    errors, regrets = [], []
    skipped = 0
    for row in rows:
        replay = []
        best = None
        for i in range(10):
            signal = row["lambda"] * row[f"signal{i}"] // 2048
            if best is not None and row["lambda"] < (1 << 19) and signal >= best:
                require(row[f"cost{i}"] >= best, "signal bound discarded a better candidate")
                skipped += 1
            best = row[f"cost{i}"] if best is None else min(best, row[f"cost{i}"])
            errors.append((row[f"est{i}"] - row[f"replay{i}"]) / 256)
            replay.append(row[f"sse{i}"] * 2048 + row["lambda"] * (row[f"replay{i}"] + row[f"signal{i}"]))
        winner = row["winner"]
        require(row[f"cost{winner}"] == min(row[f"cost{i}"] for i in range(10)), "unexpected trace winner")
        regrets.append((replay[winner] - min(replay)) / 2048)
    absolute = sorted(map(abs, errors))
    return {"blocks": len(rows), "bias_bits": sum(errors) / len(errors),
            "signal_bound_fraction": skipped / len(errors),
            "mae_bits": sum(map(abs, errors)) / len(errors),
            "p95_abs_bits": absolute[95 * len(absolute) // 100],
            "ranking_loss_fraction": sum(r > 0 for r in regrets) / len(rows),
            "mean_regret": sum(regrets) / len(rows), "max_regret": max(regrets)}


def audit_groups(rows):
    groups = defaultdict(list)
    for row in rows:
        # Best prediction residual is a coding difficulty proxy, not source variance.
        residual = min(row[f"satd{i}"] for i in range(10))
        keys = {"scene": row["scene"], "mode": row["winner"], "qindex": row["qindex"],
                "position": row["block"], "nonzero_neighbors": row["left"] + row["above"],
                "min_satd": "low" if residual < 64 else "medium" if residual < 256 else "high"}
        for field, value in keys.items():
            groups[row["split"], row["pass"], field, value].append(row)
    for (split, stage, field, value), samples in groups.items():
        yield {"split": split, "pass": stage, "field": field, "value": value, **audit_rates(samples)}


def photo_expansion(rows):
    results = {}
    for threshold in range(1, 5):
        losses = []
        stopped = 0
        for row in rows:
            costs = [row[f"cost{i}"] for i in range(10)]
            stop = min(costs[:4]) <= threshold * row["lambda"]
            if threshold == 1:
                require(row["adaptive_trials"] == (4 if stop else 10), "C photo expansion mismatch")
            stopped += stop
            losses.append(min(costs[:4]) - min(costs) if stop else 0)
        results[threshold] = {"stopped": stopped, "blocks": len(rows), "misses": sum(d > 0 for d in losses),
                              "mean_regret": sum(losses) / len(rows), "max_regret": max(losses)}
    return results


def expansion(rows, threshold):
    losses = []
    trials = cost = 0
    for row in rows:
        costs = [row[f"cost{i}"] for i in range(10)]
        scale = row["lambda"]
        units = threshold if row["qindex"] >= 12 else 2
        count = 1 if costs[0] <= scale else 4 if min(costs[:4]) <= units * scale else 10
        if threshold == 3:
            require(row["adaptive_trials"] == count, "C expansion decision disagrees with offline rule")
        trials += count
        cost += min(costs)
        losses.append(min(costs[:count]) - min(costs))
    return {"mean_candidates": trials / len(rows), "relative_regret": sum(losses) / max(cost, 1),
            "p99_regret": sorted(losses)[99 * len(rows) // 100], "max_regret": max(losses)}


def collect(encoder, split, corpus_dir, edges, qualities, timeout, work, flags=("--rdo-legacy",)):
    records, raw = {}, []
    out = work / "last.webp"
    expected = ["pass", "mb", "block", "qindex",
                *(f"{name}{i}" for name in ("satd", "cost", "sse", "est", "replay", "signal") for i in range(10)),
                "left", "above", "lambda", "winner", "adaptive_trials"]
    for photo, image in inputs(split, corpus_dir, edges):
        takes = records.setdefault(image["scene"], [])
        for q in qualities:
            result = run([encoder, *flags, "--q", str(q), "--rdo-trace", photo, out], timeout)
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
    parser.add_argument("--audit-flags", help="audit a search policy without fitting the proxy-mode shortlist")
    parser.add_argument("--tuning-dir", type=Path)
    parser.add_argument("--evaluation-dir", type=Path)
    parser.add_argument("--training-split", choices=("tuning", "training"), default="tuning")
    parser.add_argument("--validation-split", choices=("evaluation", "validation"), default="evaluation")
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
            if args.audit_flags is not None:
                flags = shlex.split(args.audit_flags)
                require("--q" not in flags, "use --q separately")
                rows = []
                scenes = set()
                for split, corpus in ((args.training_split, args.tuning_dir),
                                      (args.validation_split, args.evaluation_dir)):
                    records, samples = collect(encoder, split, corpus, args.edges, args.q, args.timeout, Path(work), flags)
                    require(scenes.isdisjoint(records), "training and validation scenes overlap")
                    scenes.update(records)
                    rows.extend(samples)
                args.out_dir.mkdir(parents=True)
                write_csv(args.out_dir / "trace.csv", rows)
                write_csv(args.out_dir / "audit.csv", list(audit_groups(rows)))
                report = {"encoder_sha256": sha256_file(Path(encoder)), "flags": flags}
                if not flags:
                    for split in (args.training_split, args.validation_split):
                        # The legacy proxy encodes the DC signal as zero.
                        photo = [r for r in rows if r["split"] == split and r["signal0"] != 0]
                        if photo:
                            report[f"{split}-photo-expansion"] = photo_expansion(photo)
                for split, stage in sorted({(r["split"], r["pass"]) for r in rows}):
                    report[f"{split}-pass{stage}"] = audit_rates(
                        [r for r in rows if r["split"] == split and r["pass"] == stage])
                (args.out_dir / "audit.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
                return
            tuning, raw_tuning = collect(encoder, args.training_split, args.tuning_dir, args.edges, args.q,
                                         args.timeout, Path(work))
            fit = [row for scene in tuning.values() for row in scene]
            models = [(gap, summarize(fit, gap)) for gap in (5, 10, 15, 20, 30, 40, 60, 80, 120, 160, 200)]
            fixed = summarize(fit, None)
            qualifying = [(gap, row) for gap, row in models if row["recall"] >= fixed["recall"]]
            gap = min(qualifying, key=lambda item: (item[1]["mean_candidates"], item[0]))[0] if qualifying else None
            rules = {n: expansion(raw_tuning, n) for n in range(2, 9)}
            require(rules[2]["max_regret"] == 0, "exact mode bound discarded a better candidate")
            threshold = min((n for n in rules if rules[n]["relative_regret"] <= .001),
                            key=lambda n: rules[n]["mean_candidates"])
            evaluation, raw_evaluation = collect(encoder, args.validation_split, args.evaluation_dir, args.edges, args.q,
                                                  args.timeout, Path(work))
        require(not set(tuning) & set(evaluation), "tuning and evaluation scenes overlap")
        require(expansion(raw_evaluation, 2)["max_regret"] == 0, "validation failed exact mode bound")
        expansion(raw_evaluation, 3)
        summary = {
            "expansion_threshold": threshold, "expansion_training": rules,
            "expansion_validation": expansion(raw_evaluation, threshold),
            "audit": {f"{split}-pass{n}": audit_rates([row for row in rows if row["pass"] == n])
                      for split, rows in ((args.training_split, raw_tuning), (args.validation_split, raw_evaluation))
                      for n in (1, 2)},
            "encoder_sha256": sha256_file(Path(encoder)), "gap_pct": gap, "tuning_fixed6": fixed,
            "tuning_models": dict(models), "qualification": "tuning recall at least fixed-six recall",
            "evaluation": {scene: {"fitted": summarize(trace, gap) if gap is not None else None,
                                   "fixed6": summarize(trace, None)} for scene, trace in evaluation.items()},
        }
        args.out_dir.mkdir(parents=True)
        write_csv(args.out_dir / "trace.csv", raw_tuning + raw_evaluation)
        write_csv(args.out_dir / "audit.csv", list(audit_groups(raw_tuning + raw_evaluation)))
        (args.out_dir / "fit.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        print(f"Fitted gap: {gap if gap is not None else 'none met tuning recall'}; "
              f"{len(raw_tuning)} tuning and {len(raw_evaluation)} evaluation blocks")
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"error: {error}\n")


if __name__ == "__main__":
    main()
