#!/usr/bin/env python3
"""Offline bounded WebP quality search. Never publish an over-budget file."""

import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from benchmark_encoder import accept_webp, executable, require
from benchmark_encoder_exact import measure


def search(encoder, source, output, cap, timeout, trial=None):
    require(cap > 0 and timeout > 0, "cap and timeout must be positive")
    require(not output.exists(), "choose a new output path")
    start = time.perf_counter_ns()
    attempts = []
    winner = None
    with tempfile.TemporaryDirectory(dir=output.parent) as work:
        candidate = Path(work) / "candidate.webp"
        saved = Path(work) / "winner.webp"

        def probe(q):
            nonlocal winner
            flags = ["--photo-trial", trial] if trial else []
            candidate.unlink(missing_ok=True)
            stats = measure([encoder, "--q", str(q), *flags, source, candidate], timeout)
            size = len(accept_webp(candidate))
            attempts.append({"q": q, "bytes": size, **stats})
            if size <= cap and (winner is None or q > winner["q"]):
                candidate.replace(saved)
                winner = attempts[-1]

        for q in (100, 90, 75, 50, 25, 0):
            probe(q)
            if q == 100 and winner:
                break
        # Probe both sides of the closest observed sizes, including infeasible
        # anchors. A size reversal must not discard an entire quality interval.
        for step in (12, 6, 3, 1):
            if winner and winner["q"] == 100:
                break
            seen = {a["q"] for a in attempts}
            # q0 forces legacy analysis. Always test the other side of that
            # discontinuity before settling for q0 or declaring failure.
            check_floor = step == 1 and (not winner or not winner["q"]) and 1 not in seen
            if check_floor:
                probe(1)
                seen.add(1)
            anchors = sorted(attempts, key=lambda a: abs(a["bytes"] - cap))
            for direction in ((1,) if check_floor else (1, -1)):
                for anchor in anchors:
                    q = anchor["q"] + direction * step
                    if 0 <= q <= 100 and q not in seen and (not winner or q > winner["q"]):
                        probe(q)
                        seen.add(q)
                        break
        if winner:
            require(len(accept_webp(saved)) == winner["bytes"] <= cap, "invalid winner size")
            saved.rename(output)
    return {"cap": cap, "winner": winner, "utilization": winner["bytes"] / cap if winner else None,
            "attempts": attempts, "elapsed_ns": time.perf_counter_ns() - start,
            "peak_child_bytes": max((a.get("peak_working_set", 0) for a in attempts)) or None}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--encoder", required=True)
    parser.add_argument("--cap", type=int, required=True)
    parser.add_argument("--timeout", type=int, default=30)
    parser.add_argument("--trial", choices=("local", "three", "four", "lambda6", "lambda8", "perceptual"))
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    try:
        result = search(executable(args.encoder), args.source, args.output, args.cap, args.timeout, args.trial)
        print(json.dumps(result))
        if not result["winner"]:
            parser.exit(1, "no feasible encode found within search limit\n")
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"error: {exc}\n")
