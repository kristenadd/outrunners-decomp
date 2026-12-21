"""
Name:        align.py
Description: the World program's addresses in a region's (orunnersu, orunnersj): the two code chips' images
             aligned byte by byte, and a map of every World address that lies in a matched stretch to its place
             in the region's program

license:BSD-3-Clause

The three programs are one source built three ways (their signatures carry the same build time): the region's
own code and data are inserted, taken out or changed in places, and everything else moves with them. The
alignment is git's diff of the two images a byte a line (Myers, --minimal); a stretch it matches is the same
bytes at both places. Usage (a module): align(world_image, region_image) -> Alignment.
"""
import bisect
import re
import subprocess
import tempfile
from pathlib import Path

CODE_END = 0x40000    # the code chips' 256 KB; the data chips (100000-1FFFFF) are the same in every region


class Alignment:
    def __init__(self, segments, world, region):
        self.segments = segments                  # [(world_start, world_end, region_start)], sorted
        self.starts = [segment[0] for segment in segments]
        self.world, self.region = world, region

    def map(self, address):
        """The region's address of a World address in a matched stretch; None in a changed one."""
        if address >= CODE_END:
            return address
        index = bisect.bisect_right(self.starts, address) - 1
        if index < 0:
            return None
        start, end, region_start = self.segments[index]
        return region_start + address - start if address < end else None

    def map_near(self, address):
        """As map, or for an address in a changed stretch, the region's address after the stretch before it
        (where the changed bytes start there too): (address, exact)."""
        mapped = self.map(address)
        if mapped is not None:
            return mapped, True
        index = bisect.bisect_right(self.starts, address) - 1
        if index < 0:
            return address, False
        start, end, region_start = self.segments[index]
        changed_region = region_start + end - start
        following = self.segments[index + 1] if index + 1 < len(self.segments) else (CODE_END, CODE_END, CODE_END)
        if following[0] - end == following[2] - changed_region:
            return changed_region + address - end, True    # (as many bytes changed for as many: in place)
        # (moved as what is before it moved: a table the region made longer or shorter starts where it did)
        return min(address + region_start - start, following[2]), False

    def changed(self):
        """The changed stretches: [(world_start, world_end, region_start, region_end)]."""
        stretches = []
        for (start, end, region_start), following in zip(self.segments, self.segments[1:] + [None]):
            next_world, next_region = (following[0], following[2]) if following else (CODE_END, CODE_END)
            if next_world > end or next_region > region_start + end - start:
                stretches.append((end, next_world, region_start + end - start, next_region))
        return stretches


def align(world, region, minimum=4):
    """The alignment of two program images' code (the first CODE_END bytes). Matched runs shorter than
    'minimum' bytes inside changed stretches are taken as changed (a byte diff matches single bytes by chance)."""
    with tempfile.TemporaryDirectory() as folder:
        paths = []
        for name, image in (("world", world), ("region", region)):
            path = Path(folder) / f"{name}.hex"
            path.write_text("".join(f"{byte:02x}\n" for byte in image[:CODE_END]))
            paths.append(str(path))
        diff = subprocess.run(["git", "diff", "--no-index", "--minimal", "-U0", *paths],
                              capture_output=True, text=True).stdout
    segments, world_at, region_at = [], 0, 0
    for match in re.finditer(r"^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", diff, re.M):
        a, a_count = int(match[1]), int(match[2] or 1)
        b, b_count = int(match[3]), int(match[4] or 1)
        a_start = a - 1 if a_count else a
        b_start = b - 1 if b_count else b
        if a_start > world_at:
            segments.append([world_at, a_start, region_at])
        world_at, region_at = a_start + a_count, b_start + b_count
    if world_at < CODE_END:
        segments.append([world_at, CODE_END, region_at])
    # short matches between changes are chance
    kept = [segment for index, segment in enumerate(segments)
            if segment[1] - segment[0] >= minimum or index == 0 or index == len(segments) - 1]
    return Alignment([tuple(segment) for segment in kept], world, region)
