#!/usr/bin/env sh
set -eu

# Generates a deterministic manifest of libwebp-mirrored RGB->YUV420 (I420) bytes.
# Output format (sorted):
#   images/synthetic/tiny/png-in/foo.png  <sha256>

ROOT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cd "$ROOT_DIR"

make -s enc_m05_yuvdump >/dev/null

{
	found=0
	for f in images/synthetic/tiny/png-in/*.png; do
		if [ ! -f "$f" ]; then
			continue
		fi
		found=1
		h=$(./build/enc_m05_yuvdump --i420 "$f" - 2>/dev/null | sha256sum | awk '{print $1}')
		printf '%s  %s\n' "$f" "$h"
	done
	if [ "$found" -eq 0 ]; then
		echo "No PNGs found under images/synthetic/tiny/png-in" >&2
		exit 1
	fi
} | LC_ALL=C sort
