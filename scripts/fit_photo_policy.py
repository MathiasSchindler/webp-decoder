#!/usr/bin/env python3
"""Distill a scene-level edit/trellis decision from matched-rate benchmark curves."""

import argparse
import csv
import io
import json
from pathlib import Path
import statistics
import subprocess
import tempfile

from benchmark_encoder import curve_difference, executable, frontier, inputs, require, run
from prepare_commons_corpus import sha256_file


def examples(directory, encoder, timeout):
    manifest = json.loads((directory / "run.json").read_text())
    require(manifest["tools"]["encoder"]["sha256"] == sha256_file(Path(encoder)), "encoder hash mismatch")
    with (directory / "samples.csv").open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    with tempfile.TemporaryDirectory() as work:
        for path, image in inputs(manifest["split"], None, manifest["edges"]):
            if image["scene"] not in manifest["scenes"]:
                continue
            curves = []
            for policy in ("trellis", "edit"):
                samples = [{"bytes": int(r["bytes"]), "ssimulacra2": float(r["ssimulacra2"])}
                           for r in rows if r["input_sha256"] == image["input_sha256"] and r["variant"] == policy]
                curves.append(frontier(samples, "ssimulacra2"))
            delta, _, _ = curve_difference(*curves)
            require(delta is not None, f"{path}: missing overlapping edit/trellis curves")
            result = run([encoder, "--photo-trial", "features", path, Path(work) / "out.webp"], timeout)
            blocks = list(csv.DictReader(io.StringIO(result.stderr.decode("ascii"))))
            features = {key: sum(int(b[key]) for b in blocks) // len(blocks)
                        for key in blocks[0] if key not in ("x", "y")}
            yield {**image, "features": features, "delta": delta}


def evaluate(rows, key, threshold, above):
    regrets = []
    decisions = {}
    for row in rows:
        edit = (row["features"][key] > threshold) == above
        decisions[row["input_sha256"]] = "edit" if edit else "trellis"
        regrets.append(max(0, row["delta"]) - (row["delta"] if edit else 0))
    return {"mean": statistics.mean(regrets), "worst": max(regrets), "decisions": decisions}


def fit(train, valid):
    require(train and valid, "need training and validation samples")
    for key in ("scene", "input_sha256"):
        require(not {r[key] for r in train}.intersection(r[key] for r in valid), f"overlapping {key}")
    candidates = []
    for key in train[0]["features"]:
        values = sorted({r["features"][key] for r in train})
        for threshold in [(a + b) // 2 for a, b in zip(values, values[1:])] + [values[-1]]:
            for above in (False, True):
                result = evaluate(train, key, threshold, above)
                candidates.append((result["mean"], result["worst"], key, threshold, above))
    _, _, *rule = min(candidates)
    return {"rule": rule, "training": evaluate(train, *rule), "validation": evaluate(valid, *rule),
            "dark_fallback": evaluate(valid, "mean", 63, True), "always_trellis": evaluate(valid, "mean", 255, True),
            "examples": train + valid}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--encoder", required=True)
    parser.add_argument("--timeout", type=int, default=30)
    parser.add_argument("training", type=Path)
    parser.add_argument("validation", type=Path)
    try:
        args = parser.parse_args()
        program = executable(args.encoder)
        print(json.dumps(fit(*(list(examples(d, program, args.timeout)) for d in (args.training, args.validation))),
                         indent=2))
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"error: {exc}\n")
