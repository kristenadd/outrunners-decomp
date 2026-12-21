"""
Name:        region_symbols.py
Description: a region's symbols (orunnersu, orunnersj) from symbols.txt: every address of the World program
             moved to its place in the region's (align.py), for tools/decompile.py --symbols

license:BSD-3-Clause

Usage: ORUNNERS_REGION=usa python tools/regions/region_symbols.py [--out FILE] [--report]
The lines that place something (an address in the first column), the locals (the instructions' addresses) and the
exits are moved; the rest is the same. A name whose address falls in a stretch the region changed is placed after
the stretch before it, and listed (--report), with the stretches: the region's own code is there. Names placed by
hand, where that is not right, are in tools/regions/<region>_places.txt.
"""
import re
import sys
from pathlib import Path

TOOLS = Path(__file__).resolve().parents[1]
for _folder in (str(TOOLS), str(TOOLS / "regions")):    # (after the folders already there: the core's modules first)
    if _folder not in sys.path:
        sys.path.append(_folder)

import orunners_rom as rom  # noqa: E402
from align import align  # noqa: E402

ROOT = TOOLS.parent


def region_alignment(source=ROOT / "rom"):
    chips = rom.load_set(source)
    region = rom.REGIONS[rom.REGION]
    world = rom.interleave32(chips[rom.REGIONS["world"][0]], chips[rom.REGIONS["world"][1]])
    image = rom.interleave32(chips[region[0]], chips[region[1]])
    return align(bytes(world), bytes(image)), chips


def translate(text, alignment, overrides=None):
    """symbols.txt's text for the region: (text, [(name, world, region) placed near])."""
    near = []
    overrides = overrides or {}

    def move(address, name):
        if name in overrides:
            return overrides[name]
        moved, exact = alignment.map_near(address)
        if not exact:
            near.append((name, address, moved))
        return moved

    out = []
    for line in text.splitlines(keepends=True):
        match = re.match(r"^([0-9A-F]{6})(\s+)(\S+)(\s+)(\S+)", line)
        if match and int(match[1], 16) < 0x40000:
            moved = move(int(match[1], 16), match[5])
            line = f"{moved:06X}" + line[6:]
        elif re.match(r"^(local|exit)\s", line):
            parts = re.split(r"(\s+)", line)
            # local FUNC ADDRS ...; exit  FUNC  ADDR
            for index in range(len(parts)):
                if index >= 4 and re.fullmatch(r"[0-9A-F]{6}(,(?:[0-9A-F]{6}|\w+))*", parts[index]):
                    parts[index] = ",".join(f"{move(int(a, 16), parts[2]):06X}" if re.fullmatch(r"[0-9A-F]{6}", a)
                                            else a for a in parts[index].split(","))
                    break
            line = "".join(parts)
        out.append(line)
    return "".join(out), near


def line_key(line):
    """(kind, name) of a line that names something: an address's line, a comment; None for the rest"""
    match = re.match(r"^[0-9A-F]{6}\s+(\S+)\s+(\S+)", line)
    if match:
        return match[1], match[2]
    match = re.match(r"^comment\s+(\S+)", line)
    return ("comment", match[1]) if match else None


def with_extras(text, extras):
    """symbols.txt's text with the region's own lines: each takes the place of the line of the same kind and name
    (a function's or table's that the region moved or changed), or of a variable's at the same address (one the
    region uses for something else), or is added at the end. A line "- TEXT" takes out the lines that start with TEXT"""
    drops = [line[2:].rstrip("\n") for line in extras.splitlines(keepends=True) if line.startswith("- ")]
    lines = [line for line in extras.splitlines(keepends=True)
             if line.strip() and not line.startswith("#") and not line.startswith("- ")]
    text = "".join(line for line in text.splitlines(keepends=True)
                   if not any(line.startswith(drop) for drop in drops))
    keys = {line_key(line): line for line in lines if line_key(line)}
    places = {(line.split()[1], line[:6]): line for line in lines if re.match(r"^[0-9A-F]{6}\s", line)}
    used = set()
    out = []
    for line in text.splitlines(keepends=True):
        key = line_key(line)
        place = (line.split()[1], line[:6]) if re.match(r"^[0-9A-F]{6}\s", line) else None
        extra = keys.get(key) if key else None
        extra = extra or (places.get(place) if place and place[0] in ("var", "io") else None)
        if extra is None:
            out.append(line)
        elif id(extra) not in used:
            out.append(extra)
            used.add(id(extra))
    out += [line for line in lines if id(line) not in used]
    return "".join(out)


def translate_crossings(text, alignment):
    """read_crossings.txt's text for the region: its lines are an address and a name"""
    out = []
    for line in text.splitlines(keepends=True):
        match = re.match(r"^([0-9A-F]{6})(\s)", line)
        if match and int(match[1], 16) < 0x40000:
            line = f"{alignment.map_near(int(match[1], 16))[0]:06X}" + line[6:]
        out.append(line)
    return "".join(out)


def main():
    out = ROOT / "build" / "regions" / rom.REGION / "symbols.txt"
    if "--out" in sys.argv:
        out = Path(sys.argv[sys.argv.index("--out") + 1])
    alignment, _ = region_alignment()
    overrides = {}
    places = Path(__file__).resolve().parent / f"{rom.REGION}_places.txt"
    if places.exists():
        for line in places.read_text().splitlines():
            fields = line.split("#")[0].split()
            if len(fields) == 2:
                overrides[fields[0]] = int(fields[1], 16)
    text, near = translate((ROOT / "symbols.txt").read_text(), alignment, overrides)
    extras = Path(__file__).resolve().parent / f"{rom.REGION}_symbols.txt"
    if extras.exists():
        text = with_extras(text, extras.read_text())
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(text)
    (out.parent / "read_crossings.txt").write_text(translate_crossings((ROOT / "read_crossings.txt").read_text(), alignment))
    print(f"{rom.REGION}: {out} ({len(near)} names in changed stretches)")
    if "--report" in sys.argv:
        for name, world, region in near:
            print(f"  {name:40} {world:06X} -> {region:06X}?")
        for stretch in alignment.changed():
            print("  changed %06X-%06X -> %06X-%06X" % stretch)


if __name__ == "__main__":
    main()
