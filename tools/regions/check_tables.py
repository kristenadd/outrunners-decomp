"""Checks a region's symbols: each table of 32-bit pointers starts with the World table's first pointer, moved"""
import re
import sys
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parents[1]), str(Path(__file__).resolve().parent)]
import orunners_rom as rom  # noqa: E402
from region_symbols import region_alignment, ROOT  # noqa: E402

alignment, chips = region_alignment()
world, region = alignment.world, alignment.region
moved = {}
for line in (ROOT / "build" / "regions" / rom.REGION / "symbols.txt").read_text().splitlines():
    match = re.match(r"^([0-9A-F]{6})\s+table\s+(\S+)\s+u32\b", line)
    if match:
        moved[match[2]] = int(match[1], 16)
bad = 0
for line in (ROOT / "symbols.txt").read_text().splitlines():
    match = re.match(r"^([0-9A-F]{6})\s+table\s+(\S+)\s+u32\b", line)
    if not match or int(match[1], 16) >= 0x40000 or match[2] not in moved:
        continue
    at, to = int(match[1], 16), moved[match[2]]
    first = int.from_bytes(world[at:at + 4], "little")
    there = int.from_bytes(region[to:to + 4], "little")
    expected = alignment.map_near(first)[0] if first < 0x40000 else first
    if there != expected:
        bad += 1
        print(f"  {match[2]:44} {at:06X}->{to:06X}: first {first:06X} -> {there:06X}, expected {expected:06X}")
print(f"{rom.REGION}: {len(moved)} pointer tables, {bad} not as expected")
