#!/bin/bash
# Compares the video hashes of every scenario (tests/controls) drawn by a headless build against a folder of
# hashes recorded before (one NAME.video per scenario), whole and in bands of rows (--video-parts), so a change
# of the renderer for speed can be checked to draw the same frames.
# Usage: compare_video.sh HEADLESS ASSETS BASELINE_FOLDER [PARTS...]
set -u
headless=$1 assets=$2 baseline=$3
shift 3
parts=${*:-1 3 4}
root=$(cd "$(dirname "$0")/../../.." && pwd)
work=$(mktemp -d)
failed=0
for script in "$root"/tests/controls/*.txt; do
	name=$(basename "$script" .txt)
	for n in $parts; do
		"$headless" --assets "$assets" --script "$script" --video-parts "$n" --video-hashes "$work/$name.$n" >/dev/null 2>&1
		if cmp -s "$work/$name.$n" "$baseline/$name.video"; then
			echo "same     $name ($n parts)"
		else
			echo "DIFFERS  $name ($n parts)"
			failed=1
		fi
	done
done
rm -rf "$work"
exit $failed
