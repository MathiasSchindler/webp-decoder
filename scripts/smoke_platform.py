#!/usr/bin/env python3
"""Exercise the production CLIs on Wikimedia Commons photos."""

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import zlib


ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / "images" / "commons-sources.json"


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


def commons_cases(corpus):
    recipe = json.loads(SOURCES.read_text(encoding="utf-8"))
    cases = []
    for source in recipe["sources"]:
        for edge in recipe["long_edges"]:
            stem = f"{source['id']}-le{edge}"
            png = corpus / "prepared" / f"{stem}.png"
            webps = [corpus / "generated-webp" / f"{stem}-q{q}.webp" for q in recipe["qualities"]]
            for path in [png, *webps]:
                require(path.is_file(),
                        f"missing Commons fixture: {path}; run python scripts/prepare_commons_corpus.py "
                        f"--out-dir \"{corpus}\"")
            with png.open("rb") as stream:
                header = stream.read(24)
            require(len(header) == 24 and header[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR",
                    f"{png}: invalid PNG header")
            width = int.from_bytes(header[16:20], "big")
            height = int.from_bytes(header[20:24], "big")
            longest = min(edge, max(source["width"], source["height"]))
            require(width > 0 and height > 0 and max(width, height) == longest,
                    f"{png}: unexpected dimensions {width}x{height}; expected a {longest} px long edge")
            cases.append((png, webps, width, height))
    require(cases and recipe["qualities"], "Commons recipe must specify at least one source, size, and quality")
    return cases


def check_ppm(ppm, width, height, source):
    header = f"P6\n{width} {height}\n255\n".encode("ascii")
    require(ppm.startswith(header) and len(ppm) == len(header) + 3 * width * height,
            f"{source}: wrong PPM dimensions or pixel count")
    return header


def check_commons(cases, decoder, encoder, dwebp):
    with tempfile.TemporaryDirectory(prefix="webp-commons-test-") as directory:
        scratch = Path(directory)
        actual = scratch / "decoder.ppm"
        oracle = scratch / "libwebp.ppm"
        encoded = scratch / "encoded.webp"
        decode_checks = 0
        encode_checks = 0
        for png, webps, width, height in cases:
            for webp in webps:
                compare_oracle(webp, width, height, decoder, dwebp, actual, oracle)
                decode_checks += 1
            run(encoder, png, encoded)
            compare_oracle(encoded, width, height, decoder, dwebp, actual, oracle, source=png)
            encode_checks += 1
        png, _, width, height = cases[0]
        photo = next(case[0] for case in cases if max(case[2:]) == 896)
        check_photo_search(png, photo, encoder, decoder, scratch)
        freesia = png.parents[1] / "lowkey" / "prepared" / "commons-68178433-le896.png"
        if freesia.is_file():
            check_ac_retention(freesia, encoder, decoder, dwebp, scratch)
            check_silhouette(freesia, encoder, decoder, scratch)
        check_segmentation(png, width, height, decoder, encoder, dwebp, scratch)
        check_auto_loopfilter(png, width, height, decoder, encoder, dwebp, scratch)
        check_token_partitions(png, width, height, decoder, encoder, dwebp, scratch)
        largest = max(cases, key=lambda case: case[2] * case[3])[0]
        check_token_schedule(png, largest, encoder, scratch)
        check_rdo_trials(png, width, height, decoder, encoder, dwebp, scratch)
        check_i16_neighbours(decoder, encoder, scratch)
    print(f"Commons oracle checks passed: {decode_checks} decoder fixtures, {encode_checks} encoder round trips")


def compare_oracle(webp, width, height, decoder, dwebp, actual, oracle, source=None):
    run(decoder, "-ppm", webp, actual)
    run(dwebp, "-quiet", webp, "-ppm", "-o", oracle)
    pixels = actual.read_bytes()
    check_ppm(pixels, width, height, source or webp)
    require(pixels == oracle.read_bytes(), f"{source or webp}: decoder pixels differ from dwebp")


def check_ac_retention(photo, encoder, decoder, dwebp, scratch):
    output = scratch / "retain.webp"
    for trial, vertical in (("directional-pair", 0), ("directional-retain", 1)):
        run(encoder, "--q", "40", "--photo-trial", trial, photo, output)
        dump, _ = run(decoder, "-dump_mb", output, "315")
        block = re.search(rb"Y block0 coeff\[0\.\.15\]: ([^\r\n]+)", dump)
        require(block and list(map(int, block[1].split())) == [-1, 0, 0, 0, vertical] + [0] * 11,
                f"{trial}: unexpected Freesia junction coefficients")
        compare_oracle(output, 647, 896, decoder, dwebp, scratch / "retain.ppm",
                       scratch / "retain-ref.ppm", source=photo)
    print("Freesia AC retention and decoder parity passed")


def check_silhouette(photo, encoder, decoder, scratch):
    output = scratch / "silhouette.webp"

    def encode(trial, *flags):
        run(encoder, "--q", "19", "--photo-trial", trial, *flags, photo, output)
        return output.read_bytes()

    pair = encode("directional-pair")
    guarded = encode("directional-silhouette")
    require(guarded != pair and len(guarded) == len(pair), "Freesia silhouette guard did not activate at equal size")
    info, _ = run(decoder, "-info", output)
    require(re.search(rb"(?m)^  Level:[ \t]+24\b", info), "Freesia silhouette did not retain the base filter")
    require(encode("directional-silhouette", "--loopfilter-auto") == pair, "explicit filter did not bypass guard")


def check_photo_search(small, photo, encoder, decoder, scratch):
    output = scratch / "photo-search.webp"

    def encode(png, *flags):
        run(encoder, *flags, png, output)
        return output.read_bytes()

    policy = ("--rdo-single", "--rdo-fractional", "--bpred-rdo-signal", "entropy",
              "--bpred-rdo-lambda-mul", "7", "--bpred-rdo-qscale-uv-ac", "100")
    default = encode(photo)
    for path in (small, photo):
        baseline = encode(path)
        for trial in ("off", "features", "duplicate", "ordered", "exact"):
            require(encode(path, "--photo-trial", trial) == baseline, f"{trial} changed bytes on {path}")
    preset = ("--photo-trial", "perceptual")
    require(encode(photo, *preset) == encode(photo, "--loopfilter-soft", *preset),
            "color preset did not select capped deblocking")
    require(encode(photo, *preset, "--no-loopfilter") == encode(photo, "--no-loopfilter", *preset),
            "filter override depends on preset argument order")
    for trial in ("gradient", "stable", "gradient-stable", "detail-tie", "confident"):
        for override in ("--loopfilter-auto", "--loopfilter", "--no-loopfilter", "--loopfilter-soft"):
            require(encode(photo, "--photo-trial", trial, override) == encode(photo, override),
                    f"{trial} ignored {override}")
    require(encode(small, "--photo-trial", "detail-tie") == encode(small),
            "detail-tie changed fallback bytes")
    require(encode(photo, "--photo-trial", "detail-tie") == encode(photo, "--photo-trial", "stable") != default,
            "detail tie-breaker did not retain the gentler level on the weaver")
    require(encode(photo, "--photo-trial", "fitted-pair") in
            (encode(photo, "--photo-trial", "adaptive-band"), encode(photo, "--photo-trial", "close-pair")),
            "fitted policy did not reproduce either branch")
    content = ("--photo-trial", "content-band")
    require(encode(photo, *content) not in (default, encode(photo, "--photo-trial", "adaptive-band")),
            "content-band did not distinguish protected blocks on the weaver")
    require(encode(photo, "--q", "95", *content) == encode(photo, "--q", "95"),
            "content-band edited an unsegmented photo")
    coarse = encode(photo, "--q", "20")
    require(coarse == encode(photo, "--q", "20", "--photo-trial", "confident") !=
            encode(photo, "--q", "20", "--loopfilter-auto"),
            "coarse photo did not use confident deblocking or ignored explicit edge SSE")
    require(coarse == encode(photo, "--q", "20", "--rdo-trace"), "tracing changed coarse photo filtering")
    require(encode(photo, "--q", "75", "--loopfilter-auto") == default,
            "confident deblocking leaked into normal quality")
    directional = ("directional-balanced", "directional-edges", "directional-peak", "directional-silhouette",
                   "directional-pair", "directional-tight", "directional-retain",
                   "directional-rgb", "directional-boundary")
    for trial in directional:
        require(encode(photo, "--photo-trial", trial) == default,
                f"{trial} leaked into ordinary photo search")
    for trial in ("directional", *directional, "confident", "smooth-map", "content-band"):
        require(encode(small, "--photo-trial", trial) == encode(small),
                f"{trial} changed small-image fallback")
    levels = []
    for flags in ((), ("--photo-trial", "stable")):
        encode(photo, *flags)
        info, _ = run(decoder, "-info", output)
        levels.append(int(re.search(rb"(?m)^  Level:[ \t]+([0-9]+)$", info)[1]))
    require(0 < levels[1] < levels[0], f"{photo}: expected gentler near-tie filter, got {levels}")
    run(encoder, "--mode", "dc", "--loopfilter-soft", photo, output, status=2)
    for trial, offsets in (("three", (-4, 0, 4)), ("four", (-4, -1, 1, 4))):
        encode(photo, "--photo-trial", trial)
        grid, _ = run(decoder, "-dump_mb", output, "csv")
        pairs = {tuple(map(int, row.split(b",")[1:3])) for row in grid.splitlines()[1:]}
        require(pairs == {(i, 26 + d) for i, d in enumerate(offsets)}, f"{trial}: unexpected segments {pairs}")
    run(encoder, "--photo-trial", "masked", "--rdo-legacy", photo, output, status=2)
    budget = scratch / "budget.webp"
    command = ("-B", ROOT / "scripts" / "encode_budget.py", "--encoder", encoder, "--cap")
    report, _ = run(sys.executable, *command, "1", small, budget, status=1)
    failed = json.loads(report)
    require(not budget.exists() and failed["winner"] is None, "infeasible budget wrote output")
    require(1 in {r["q"] for r in failed["attempts"]}, "search missed the q0/q1 policy boundary")
    cap = len(encode(small, "--q", "75"))
    report, _ = run(sys.executable, *command, str(cap), small, budget)
    result = json.loads(report)
    require(result["winner"]["bytes"] == budget.stat().st_size <= cap and len(result["attempts"]) <= 14,
            "bounded search exceeded size or retry limit")
    require(default == encode(photo, *policy, "--segmentation-detail"), "q75 photo search not selected")
    require(default == encode(photo, "--rdo-trace"), "tracing changed automatic search")
    legacy = encode(photo, "--rdo-legacy")
    require(default != legacy and legacy == encode(photo, "--bpred-rdo-signal", "proxy"),
            "manual RDO settings did not preserve legacy behavior")
    require(encode(small) == encode(small, "--rdo-legacy"), "small photo did not use fallback")
    require(encode(photo, "--q", "0") == encode(photo, "--rdo-legacy", "--q", "0"),
            "quality zero did not use fallback")
    require(encode(photo, "--q", "95") == encode(photo, "--q", "95", *policy),
            "high quality still uses segmentation")


def check_segmentation(png, width, height, decoder, encoder, dwebp, scratch):
    encoded = scratch / "segmented.webp"
    repeat = scratch / "segmented-repeat.webp"
    run(encoder, "--segmentation", png, encoded)
    run(encoder, "--segmentation", png, repeat)
    require(encoded.read_bytes() == repeat.read_bytes(), f"{png}: segmented output is not deterministic")

    mb_count = ((width + 15) // 16) * ((height + 15) // 16)
    ids = set()
    for i in range(17):
        stdout, _ = run(decoder, "-dump_mb", encoded, str(i * (mb_count - 1) // 16))
        require(b"  segmentation_enabled: 1\n" in stdout, f"{png}: segmentation is missing")
        require(b"  segmentation_abs:     0\n" in stdout, f"{png}: segmentation must use quantizer deltas")
        delta = re.search(rb"(?m)^  seg_quant_idx:[ \t]+(-?\d+) (-?\d+) 0 0$", stdout)
        require(delta and int(delta[1]) != int(delta[2]), f"{png}: expected two different quantizer deltas")
        segment = re.search(rb"(?m)^  segment_id:[ \t]+([01])$", stdout)
        require(segment, f"{png}: invalid macroblock segment")
        ids.add(int(segment[1]))
        if ids == {0, 1}:
            break
    require(ids == {0, 1}, f"{png}: expected both macroblock segments")

    actual = scratch / "segmented.ppm"
    compare_oracle(encoded, width, height, decoder, dwebp, actual, scratch / "segmented-oracle.ppm", source=png)
    streamed, _ = run(decoder, "-ppm-stream", encoded)
    require(streamed == actual.read_bytes(), f"{png}: segmented streaming pixels differ")
    print(f"Segmentation check passed ({png.name}): both segments, deterministic output, oracle and streaming parity")


def check_auto_loopfilter(png, width, height, decoder, encoder, dwebp, scratch):
    fixed = scratch / "fixed-loopfilter.webp"
    auto = scratch / "auto-loopfilter.webp"
    default = scratch / "default-loopfilter.webp"
    run(encoder, "--loopfilter", png, fixed)
    run(encoder, "--loopfilter-auto", png, auto)
    run(encoder, png, default)
    require(auto.read_bytes() == default.read_bytes(), f"{png}: default encoding does not match automatic loopfilter")
    fixed_yuv, auto_yuv = scratch / "fixed.i420", scratch / "auto.i420"
    run(decoder, "-yuv", fixed, fixed_yuv)
    run(decoder, "-yuv", auto, auto_yuv)
    require(fixed_yuv.read_bytes() == auto_yuv.read_bytes(), f"{png}: filter selection changed unfiltered pixels")
    soft = scratch / "soft-loopfilter.webp"
    run(encoder, "--loopfilter-soft", png, soft)
    run(decoder, "-yuv", soft, auto_yuv)
    require(fixed_yuv.read_bytes() == auto_yuv.read_bytes(), "capped filter changed unfiltered pixels")
    levels = []
    for path in (fixed, auto, soft):
        info, _ = run(decoder, "-info", path)
        levels.append(int(re.search(rb"(?m)^  Level:[ \t]+([0-9]+)$", info)[1]))
    require(levels[2] == min(levels[1], (2 * levels[0] + 1) // 3), f"incorrect filter cap: {levels}")
    compare_oracle(auto, width, height, decoder, dwebp, scratch / "auto.ppm", scratch / "auto-oracle.ppm",
                   source=png)
    print(f"Automatic loopfilter check passed ({png.name})")


def check_token_partitions(png, width, height, decoder, encoder, dwebp, scratch):
    baseline = None
    flags = ("--segmentation", "--mb-skip", "--bpred-rdo-signal", "entropy")
    for count in (1, 2, 4, 8):
        encoded = scratch / f"partitions-{count}.webp"
        run(encoder, "--partitions", str(count), *flags, png, encoded)
        info, _ = run(decoder, "-info", encoded)
        field = re.search(rb"(?m)^  Total partitions:[ \t]+([0-9]+)$", info)
        require(field and int(field[1]) == count, f"{png}: incorrect token partition count")
        actual = scratch / "partition-decoder.ppm"
        compare_oracle(encoded, width, height, decoder, dwebp, actual, scratch / "partition-oracle.ppm",
                       source=png)
        pixels = actual.read_bytes()
        if baseline is None:
            baseline = pixels
        require(pixels == baseline, f"{png}: {count} partitions changed decoded pixels")
        streamed, _ = run(decoder, "-ppm-stream", encoded)
        require(streamed == pixels, f"{png}: {count} partitions changed streaming pixels")
        if count > 1:
            parallel = scratch / f"partitions-parallel-{count}.webp"
            run(encoder, "--partitions", str(count), "--parallel-tokens", *flags, png, parallel)
            require(encoded.read_bytes() == parallel.read_bytes(), f"{png}: {count} parallel streams changed bytes")

    repeat = scratch / "partitions-repeat.webp"
    run(encoder, "--partitions", "8", *flags, png, repeat)
    original = encoded.read_bytes()
    require(original == repeat.read_bytes(), f"{png}: multi-partition encoding is not deterministic")

    bad = bytearray(original)
    require(bad[12:16] == b"VP8 ", f"{png}: expected a simple VP8 container")
    table = 30 + (int.from_bytes(bad[20:23], "little") >> 5)
    bad[table:table + 3] = b"\xff\xff\xff"
    invalid = scratch / "invalid-partition-size.webp"
    invalid.write_bytes(bad)
    invalid_output = scratch / "invalid.ppm"
    _, diagnostic = run(decoder, "-ppm", invalid, invalid_output, status=1)
    require(b"VP8 decode/reconstruction/loopfilter failed" in diagnostic and not invalid_output.exists(),
            "oversized partition produced unexpected decoder output")

    short_payload = original[20:table + 20]
    body = b"WEBPVP8 " + len(short_payload).to_bytes(4, "little") + short_payload
    if len(short_payload) & 1:
        body += b"\x00"
    invalid.write_bytes(b"RIFF" + len(body).to_bytes(4, "little") + body)
    _, diagnostic = run(decoder, "-ppm", invalid, invalid_output, status=1)
    require(b"VP8 decode/reconstruction/loopfilter failed" in diagnostic and not invalid_output.exists(),
            "truncated partition table produced unexpected decoder output")
    print(f"Token partition check passed ({png.name}): 1/2/4/8 layouts, oracle and serial/parallel parity")


def check_token_schedule(small, large, encoder, scratch):
    a, b = scratch / "serial.webp", scratch / "scheduled.webp"
    for png, jobs in ((small, 0), (large, 4)):
        flags = ("--q", "65", "--mode", "bpred", "--partitions", "8")
        run(encoder, *flags, png, a)
        _, profile = run(encoder, "--profile", "--parallel-tokens-auto", *flags, png, b)
        require(profile.startswith(b"metric,unit,value\n"), "expected CSV encoder profile")
        require(re.search(rb"(?m)^png_inflate,ns,[1-9]\d*$", profile), "missing PNG inflate timing")
        require(f"parallel_jobs,count,{jobs}".encode() in profile.splitlines(),
                f"{png}: expected auto token schedule with {jobs} jobs")
        require(a.read_bytes() == b.read_bytes(), f"{png}: auto scheduling or profiling changed output bytes")
    print("Token scheduling check passed: small frame stays serial; four jobs handle a large eight-partition frame")


def check_rdo_trials(png, width, height, decoder, encoder, dwebp, scratch):
    a, b = scratch / "rdo-trial.webp", scratch / "rdo-trial-repeat.webp"
    for opts in (("--trellis",), ("--trellis-i16",), ("--trellis-uv",), ("--rdo-reuse",),
                 ("--trellis", "--trellis-fast"), ("--chroma-sharp",), ("--segmentation-detail",),
                 ("--rdo-lookahead", "2"), ("--rdo-lookahead", "4"), ("--rdo-shortlist-gap", "120"),
                 ("--rdo-single",), ("--rdo-fast-first",), ("--rdo-fractional",), ("--rdo-contexts", "--mb-skip"),
                 ("--rdo-step-lambda", "--segmentation"), ("--rdo-texture", "4"), ("--rdo-spatial",),
                 ("--rdo-adaptive",), ("--photo-trial", "masked"), ("--photo-trial", "edit"),
                 ("--photo-trial", "chroma2"), ("--photo-trial", "expand"),
                 ("--photo-trial", "joint"), ("--photo-trial", "y2"),
                 ("--photo-trial", "perceptual"), ("--photo-trial", "strong"),
                 ("--photo-trial", "adaptive-band"), ("--photo-trial", "content-band"),
                 ("--photo-trial", "chroma-gate"),
                 ("--photo-trial", "low-band"), ("--photo-trial", "chroma-target"),
                 ("--photo-trial", "chroma-step"), ("--photo-trial", "allocation"),
                 ("--photo-trial", "uv-discount"), ("--photo-trial", "tail"),
                 ("--photo-trial", "close-pair")):
        run(encoder, "--q", "35", *opts, png, a)
        run(encoder, "--q", "35", *opts, png, b)
        require(a.read_bytes() == b.read_bytes(), f"{png}: {opts[0]} output is not deterministic")
        compare_oracle(a, width, height, decoder, dwebp, scratch / "trial.ppm", scratch / "trial-ref.ppm",
                       source=png)
    run(encoder, "--q", "35", png, a)
    _, trace = run(encoder, "--q", "35", "--rdo-trace", png, b)
    rows = trace.splitlines()
    require(len(rows) > 1 and rows[0].startswith(b"pass,mb,block,qindex,satd0,") and
            all(len(row.split(b",")) == 69 for row in rows), "invalid exhaustive candidate trace")
    require(a.read_bytes() == b.read_bytes(), "RDO tracing changed WebP bytes")
    flags = ("--partitions", "4", "--mb-skip", "--rdo-contexts", "--rdo-fractional")
    run(encoder, *flags, png, b)
    reference = b.read_bytes()
    run(encoder, "--rdo-trace", *flags, png, b)
    require(b.read_bytes() == reference, "partitioned RDO replay changed WebP bytes")
    entropy = ("--rdo-single", "--rdo-fractional", "--bpred-rdo-signal", "entropy",
               "--segmentation-detail", "--bpred-rdo-lambda-mul", "7")
    for partitions in ("1", "2", "4", "8"):
        opts = (*entropy, "--partitions", partitions, "--mb-skip")
        run(encoder, *opts, png, b)
        reference = b.read_bytes()
        run(encoder, *opts, "--rdo-trace", png, b)
        require(reference == b.read_bytes(), f"{partitions}: entropy pruning changed trace output")
        compare_oracle(b, width, height, decoder, dwebp, scratch / "trial.ppm", scratch / "trial-ref.ppm",
                       source=png)
    for q in ("0", "100"):
        run(encoder, "--q", q, "--rdo-step-lambda", "--rdo-trace", *flags, png, b)
        compare_oracle(b, width, height, decoder, dwebp, scratch / "trial.ppm", scratch / "trial-ref.ppm",
                       source=png)
    for opts in (("--rdo-early-i16",), ("--rdo-texture", "0")):
        run(encoder, "--q", "35", *opts, png, b)
        require(a.read_bytes() == b.read_bytes(), f"{opts}: exact optimization changed bytes")
    for opts in (("--rdo-single", "--rdo-fast-first"), ("--rdo-texture", "17"),
                 ("--rdo-contexts", "--mode", "dc")):
        run(encoder, *opts, png, b, status=2)
    grid, _ = run(decoder, "-dump_mb", a, "csv")
    count = ((width + 15) // 16) * ((height + 15) // 16)
    require(len(grid.splitlines()) == count + 1 and all(len(row.split(b",")) == 42 for row in grid.splitlines()),
            "incomplete macroblock grid")
    probs, _ = run(decoder, "-dump_mb", a, "probs")
    require(len(probs) == 1056, "incomplete coefficient probability table")
    print(f"RDO trials passed ({png.name}): deterministic options, reference parity, and trace parity")


def check_i16_neighbours(decoder, encoder, scratch):
    def chunk(kind, data):
        return (len(data).to_bytes(4, "big") + kind + data +
                zlib.crc32(kind + data).to_bytes(4, "big"))

    png, webp, yuv = (scratch / name for name in ("flat.png", "flat.webp", "flat.i420"))
    raw = (b"\x00" + bytes([72]) * (32 * 3)) * 32
    header = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", b"\x00\x00\x00\x20" * 2 + b"\x08\x02\x00\x00\x00")
    fixed = zlib.compressobj(6, zlib.DEFLATED, 15, 8, zlib.Z_FIXED)
    baseline = None
    for mode, compressed in (
        ("dc", zlib.compress(raw)),
        ("dc", fixed.compress(raw) + fixed.flush()),
        ("dc", zlib.compress(raw, 0)),
        ("i16", zlib.compress(raw)),
        ("bpred-rdo", zlib.compress(raw)),
    ):
        png.write_bytes(header + chunk(b"IDAT", compressed) + chunk(b"IEND", b""))
        run(encoder, "--q", "65", "--no-loopfilter", "--mode", mode, png, webp)
        run(decoder, "-yuv", webp, yuv)
        luma = yuv.read_bytes()[:32 * 32]
        require(len(luma) == 32 * 32 and max(luma) - min(luma) <= 1,
                f"{mode}: flat luma drifted across macroblock boundaries")
        if mode == "dc":
            encoded = webp.read_bytes()
            require(baseline is None or encoded == baseline, "PNG compression mode changed WebP bytes")
            baseline = encoded
    run(encoder, "--q", "65", "--no-loopfilter", "--mode", "dc", "--chroma-sharp", png, webp)
    require(webp.read_bytes() == baseline, "chroma pre-emphasis changed a uniform neutral input")
    run(encoder, "--photo-trial", "perceptual", png, webp)
    neutral = webp.read_bytes()
    run(encoder, "--photo-trial", "perceptual", "--loopfilter-auto", png, webp)
    require(webp.read_bytes() == neutral, "neutral preset did not retain automatic deblocking")
    print("I16 neighbour check passed for a flat four-macroblock image; PNG block types encode identically")


def check_loopfilter(decoder, webp, enabled):
    info, _ = run(decoder, "-info", webp)
    level = re.search(rb"(?m)^  Level:[ \t]+([0-9]+)$", info)
    require(level and (int(level[1]) > 0) == enabled, f"{webp}: unexpected loopfilter level")


def smoke(decoder, encoder, fixture, width, height):
    with tempfile.TemporaryDirectory(prefix="webp smoke ") as directory:
        scratch = Path(directory)
        input_path = scratch / "b\u00f6undary image.webp"
        input_path.write_bytes(fixture.read_bytes())
        ppm_path, png_path, yuv_path = (scratch / name for name in ("decoded.ppm", "d\u00e9coded.png", "out.i420"))
        run(decoder, "-ppm", input_path, ppm_path)
        ppm = ppm_path.read_bytes()
        header = check_ppm(ppm, width, height, fixture)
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
        check_loopfilter(decoder, encoded, enabled=True)
        unfiltered = scratch / "unfiltered.webp"
        run(encoder, "--no-loopfilter", png_path, unfiltered)
        check_loopfilter(decoder, unfiltered, enabled=False)
        run(decoder, "-png", encoded, png_path)
        read_rgb_png(png_path, width, height)
        _, diagnostic = run(decoder, "-info", scratch / "missing.webp", status=1)
        require(b"cannot open/map" in diagnostic, "missing input diagnostic")
    print(f"Platform smoke test passed ({fixture.name})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    default = ROOT / "build"
    if os.name == "nt":
        default /= "windows-arm64"
    parser.add_argument("--build-dir", type=Path, default=default)
    parser.add_argument("--corpus-dir", type=Path, default=ROOT / "images" / "commons")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--dwebp", type=Path, help="also check the full Commons corpus against this reference decoder")
    mode.add_argument("--synthetic", action="store_true", help="use the 129x129 boundary fixture for diagnosis")
    args = parser.parse_args()
    suffix = ".exe" if os.name == "nt" else ""
    decoder = (args.build_dir / f"decoder{suffix}").resolve()
    encoder = (args.build_dir / f"encoder{suffix}").resolve()
    try:
        if args.synthetic:
            fixture = ROOT / "images" / "synthetic" / "generated" / "webp" / "gen_checker_129x129_q90.webp"
            smoke(decoder, encoder, fixture, 129, 129)
        else:
            cases = commons_cases(args.corpus_dir.resolve())
            _, webps, width, height = cases[0]
            smoke(decoder, encoder, webps[-1], width, height)
            if args.dwebp:
                check_commons(cases, decoder, encoder, args.dwebp.resolve())
    except (OSError, RuntimeError, subprocess.SubprocessError) as error:
        parser.exit(1, f"error: {error}\n")


if __name__ == "__main__":
    main()
