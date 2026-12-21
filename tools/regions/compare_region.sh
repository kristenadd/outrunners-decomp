#!/bin/bash
# Name:        compare_region.sh
# Description: every scenario (tests/controls) on the reference with a region's ROM (s32ref, ORUNNERS_REGION) and
#              on a build of the game, frame by frame: the two screens' pictures (--video-hashes)
#
# license:BSD-3-Clause
#
# Usage: tools/regions/compare_region.sh REGION HEADLESS ASSETS [SCENARIO...]
#   REGION world, usa or japan; HEADLESS an orunners_game_headless; ASSETS its assets' folder
#   (the build's own region: ORUNNERS_REGION is set for both)
set -u
root=$(cd "$(dirname "$0")/../.." && pwd)
region=$1 headless=$2 assets=$3
shift 3
out=$root/build/regions/compare/$region
mkdir -p "$out"
scenarios=${*:-$(cd "$root/tests/controls" && ls *.txt | sed 's/\.txt$//')}
one() {
	name=$1
	script=$root/tests/controls/$name.txt
	[ -s "$out/$name.ref" ] || ORUNNERS_REGION=$region "$root/build/bin/s32ref" --script "$script" --video-hashes "$out/$name.ref" >/dev/null 2>&1
	ORUNNERS_REGION=$region "$headless" --assets "$assets" --script "$script" --video-hashes "$out/$name.game" >/dev/null 2>&1
	if cmp -s "$out/$name.ref" "$out/$name.game"; then
		echo "same     $name ($(wc -l < "$out/$name.game" | tr -d ' ') frames)"
	else
		echo "DIFFERS  $name: $(cmp "$out/$name.ref" "$out/$name.game" 2>&1 | head -1)"
	fi
}
export -f one
export root out region headless assets
printf '%s\n' $scenarios | xargs -P "${JOBS:-4}" -I{} bash -c 'one {}'
