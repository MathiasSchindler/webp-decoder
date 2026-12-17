#!/usr/bin/env python3
"""Verify Wikimedia Commons originals and prepare optional WebP photo fixtures."""

import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from urllib.request import Request, urlopen


ROOT = Path(__file__).resolve().parents[1]
SOURCES = ROOT / "images" / "commons-sources.json"
EVALUATION_SOURCES = ROOT / "images" / "commons-evaluation-sources.json"
CORPUS = ROOT / "images" / "commons"
USER_AGENT = "webp-decoder-corpus/1.0 (https://github.com/MathiasSchindler/webp-decoder)"
CHUNK_SIZE = 1 << 20
RESIZE = ["-auto-orient", "-colorspace", "sRGB", "-filter", "Lanczos"]
PNG_FLAGS = ["-depth", "8", "-strip"]
WEBP_FLAGS = ["-quiet", "-m", "4", "-metadata", "none"]


def sha256_file(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(CHUNK_SIZE), b""):
            digest.update(chunk)
    return digest.hexdigest()


def download(source, stream):
    request = Request(source["url"], headers={"User-Agent": USER_AGENT})
    digest = hashlib.sha256()
    size = 0
    started = time.monotonic()
    with urlopen(request, timeout=30) as response:
        while chunk := response.read(CHUNK_SIZE):
            size += len(chunk)
            if size > source["bytes"]:
                raise ValueError(f"{source['id']}: download exceeds the pinned byte size")
            if time.monotonic() - started > 120:
                raise TimeoutError(f"{source['id']}: download exceeded 120 seconds")
            digest.update(chunk)
            stream.write(chunk)
    if size != source["bytes"] or digest.hexdigest() != source["sha256"]:
        raise ValueError(f"{source['id']}: download does not match the pinned byte size and SHA-256")


def acquire(source, path, offline):
    if path.exists():
        if path.stat().st_size != source["bytes"] or sha256_file(path) != source["sha256"]:
            raise ValueError(f"{path}: existing original does not match the manifest; move it aside before retrying")
        return
    if offline:
        raise ValueError(f"{path}: missing original in offline mode")
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as scratch:
        staged = Path(scratch) / path.name
        with staged.open("wb") as stream:
            download(source, stream)
        staged.replace(path)


def run(command, capture=False):
    result = subprocess.run(command, check=True, timeout=120, capture_output=capture, text=capture)
    return result.stdout.strip() if capture else None


def output_record(staged, destination, output, source_id, long_edge, quality=None):
    result = {
        "path": destination.relative_to(output).as_posix(),
        "source": source_id,
        "long_edge_limit": long_edge,
        "sha256": sha256_file(staged),
    }
    if quality is not None:
        result["quality"] = quality
    return result


def corpus_paths(split):
    return (SOURCES, CORPUS) if split == "tuning" else (EVALUATION_SOURCES, CORPUS / "evaluation")


def prepare(manifest_path, output, fetch_only, offline):
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest["schema_version"] != 1:
        raise ValueError("unsupported corpus manifest version")
    tools = {}
    if not fetch_only:
        for name in ("magick", "cwebp"):
            program = shutil.which(name)
            if not program:
                raise ValueError(f"{name} not found on PATH; install it or use --fetch-only")
            tools[name] = program
    output.mkdir(parents=True, exist_ok=True)
    provenance = {
        "source_manifest_sha256": sha256_file(manifest_path),
        "sources": manifest["sources"],
        "originals": [],
    }
    for source in manifest["sources"]:
        original = output / "originals" / f"{source['id']}.jpg"
        acquire(source, original, offline)
        provenance["originals"].append({"source": source["id"], "path": original.relative_to(output).as_posix()})
        print(f"Verified {original}")
    if not fetch_only:
        provenance["tools"] = {name: run([tool, "-version"], capture=True) for name, tool in tools.items()}
        provenance["recipe"] = {
            "long_edges": manifest["long_edges"],
            "qualities": manifest["qualities"],
            "resize_flags": RESIZE,
            "png_flags": PNG_FLAGS,
            "webp_flags": WEBP_FLAGS,
            "changes": "Auto-oriented, converted to RGB8 sRGB, downscaled without upscaling, metadata stripped; "
                       "WebP outputs were additionally encoded with lossy VP8.",
        }
        provenance["outputs"] = []
        with tempfile.TemporaryDirectory(dir=output) as scratch:
            staged_dir = Path(scratch)
            files = []
            for entry in provenance["originals"]:
                source_id = entry["source"]
                original = output / entry["path"]
                for edge in manifest["long_edges"]:
                    stem = f"{source_id}-le{edge}"
                    prepared = output / "prepared" / f"{stem}.png"
                    staged = staged_dir / prepared.name
                    run([tools["magick"], str(original), *RESIZE, "-resize", f"{edge}x{edge}>",
                         *PNG_FLAGS, f"PNG24:{staged}"])
                    files.append((staged, prepared))
                    provenance["outputs"].append(output_record(staged, prepared, output, source_id, edge))
                    for q in manifest["qualities"]:
                        webp = output / "generated-webp" / f"{stem}-q{q}.webp"
                        encoded = staged_dir / webp.name
                        run([tools["cwebp"], *WEBP_FLAGS, "-q", str(q), str(staged), "-o", str(encoded)])
                        files.append((encoded, webp))
                        provenance["outputs"].append(output_record(encoded, webp, output, source_id, edge, q))
            for staged, path in files:
                path.parent.mkdir(exist_ok=True)
                staged.replace(path)
    name = "originals.json" if fetch_only else "provenance.json"
    (output / name).write_text(json.dumps(provenance, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {output / name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--split", choices=("tuning", "evaluation"), default="tuning")
    parser.add_argument("--out-dir", type=Path, help="override the selected split's output directory")
    parser.add_argument("--fetch-only", action="store_true", help="verify originals without running image tools")
    parser.add_argument("--offline", action="store_true", help="reuse verified originals; never download")
    args = parser.parse_args()
    try:
        manifest, output = corpus_paths(args.split)
        prepare(manifest, (args.out_dir or output).resolve(), args.fetch_only, args.offline)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
