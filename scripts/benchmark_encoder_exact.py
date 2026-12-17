#!/usr/bin/env python3
"""Interleave exact optimizations; fail on the first differing WebP."""

import argparse
import ctypes
import hashlib
import os
from pathlib import Path
import shlex
import statistics
import subprocess
import tempfile
import time

from benchmark_encoder import executable, inputs, require, write_csv
from prepare_commons_corpus import SPLITS, sha256_file


def measure(command, timeout):
    start = time.perf_counter_ns()
    with subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as proc:
        try:
            _, err = proc.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait()
            raise
        ns = time.perf_counter_ns() - start
        require(proc.returncode == 0, f"{command}: {err.decode(errors='replace')}")
        stats = {"ns": ns}
        if os.name == "nt":
            # Keep the process handle open until both counters have been read.
            kernel = ctypes.WinDLL("kernel32", use_last_error=True)
            handle = ctypes.c_void_p(int(proc._handle))
            cycles = ctypes.c_uint64()
            counters = (ctypes.c_size_t * 10)()
            if not kernel.QueryProcessCycleTime(handle, ctypes.byref(cycles)):
                raise ctypes.WinError(ctypes.get_last_error())
            if not kernel.K32GetProcessMemoryInfo(handle, counters, ctypes.sizeof(counters)):
                raise ctypes.WinError(ctypes.get_last_error())
            stats.update(cycles=cycles.value, peak_working_set=counters[1])
        return stats


def benchmark(args):
    require(not args.out.exists(), "use a new output CSV")
    variants = {"baseline": [executable(args.baseline)]}
    for item in args.variant:
        name, sep, spec = item.partition("=")
        require(name and sep and name not in variants, "use distinct NAME=EXE [OPTIONS] variants")
        program, *opts = shlex.split(spec, posix=os.name != "nt")
        variants[name] = [executable(program.strip('"')), *opts]
    require(args.runs > 0 and args.timeout > 0, "runs and timeout must be positive")
    common = shlex.split(args.flags)
    require("--q" not in common and "--profile" not in common, "use --q separately and time without profiling")
    hashes = {name: sha256_file(Path(command[0])) for name, command in variants.items()}
    rows = []
    with tempfile.TemporaryDirectory() as work:
        output = Path(work) / "result.webp"
        names = list(variants)
        for split in args.split:
            for path, image in inputs(split, None, args.edges):
                for q in args.q:
                    digest = None
                    for iteration in range(args.runs + 1):
                        shift = iteration % len(names)
                        for name in names[shift:] + names[:shift]:
                            output.unlink(missing_ok=True)
                            stats = measure([*variants[name], *common, "--q", str(q), path, output], args.timeout)
                            current = hashlib.sha256(output.read_bytes()).hexdigest()
                            digest = digest or current
                            require(current == digest, f"{name}: changed bytes for {path} at q{q}")
                            if iteration:
                                rows.append({**image, "q": q, "variant": name, "run": iteration,
                                             "encoder_sha256": hashes[name],
                                             "flags": shlex.join([*variants[name][1:], *common]),
                                             "sha256": digest, **stats})
    args.out.parent.mkdir(parents=True, exist_ok=True)
    write_csv(args.out, rows)
    for name in names:
        times = [r["ns"] for r in rows if r["variant"] == name]
        base = [r["ns"] for r in rows if r["variant"] == "baseline"]
        print(name, len(times), "median paired ratio", statistics.median(a / b for a, b in zip(times, base)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", required=True)
    parser.add_argument("--variant", action="append", required=True, help="NAME=EXE [OPTIONS]")
    parser.add_argument("--flags", default="", help="encoder options shared by the baseline and every trial")
    parser.add_argument("--split", nargs="+", choices=SPLITS, default=["tuning", "evaluation"])
    parser.add_argument("--edges", nargs="+", type=int, default=[896])
    parser.add_argument("--q", nargs="+", type=int, default=[65])
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--timeout", type=int, default=30)
    parser.add_argument("--out", required=True, type=Path)
    try:
        benchmark(parser.parse_args())
    except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as exc:
        parser.exit(1, f"error: {exc}\n")
