#!/bin/bash
# Name:        region.sh
# Description: runs one of the game's tools on another region's program (orunnersu, orunnersj), in a root of the
#              region's own: build/regions/REGION/root, the repository's files with the region's symbols.txt and
#              read_crossings.txt (tools/regions/region_symbols.py), its own build/ and src/ (the region's C,
#              build/regions/REGION/src), and copies of tools/ and extract_assets.py (the tools find the root by
#              where they are). The repository itself is not touched
#
# license:BSD-3-Clause
#
# Usage: tools/regions/region.sh REGION COMMAND...
#   The command runs in the region's root with ORUNNERS_REGION set; a path in it is the root's (tools/..., rom, src).
#   tools/regions/region.sh usa python tools/decompile.py rom --out src
set -euo pipefail
repository=$(cd "$(dirname "$0")/../.." && pwd)
region=$1
shift
python=${PYTHON:-$(command -v python3.14 || command -v python3.13 || command -v python3.12 || command -v python3.11 \
	|| command -v python3.10 || command -v python3)}
place=$repository/build/regions/$region
root=$place/root
mkdir -p "$root/build" "$place/src"
ORUNNERS_REGION=$region "$python" "$repository/tools/regions/region_symbols.py" --out "$place/symbols.txt" >/dev/null
rsync -a --delete --exclude __pycache__ "$repository/tools/" "$root/tools/"
cp "$repository/extract_assets.py" "$root/extract_assets.py"
cp "$place/symbols.txt" "$place/read_crossings.txt" "$root/"
for entry in "$repository"/*; do
	name=$(basename "$entry")
	case $name in
		tools|extract_assets.py|symbols.txt|read_crossings.txt|build|src) ;;
		*) ln -sfn "$entry" "$root/$name" ;;
	esac
done
ln -sfn "$place/src" "$root/src"
# (the sound program is the same chip in every region: its C is the repository's)
if [ ! -e "$place/src/sound" ]; then
	ln -sfn "$repository/src/sound" "$place/src/sound"
fi
cd "$root"
ORUNNERS_REGION=$region "$@"
