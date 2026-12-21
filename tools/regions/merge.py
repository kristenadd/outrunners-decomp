"""
Name:        merge.py
Description: the game's C for every region in one: src/ from the C tools/decompile.py writes for each region's
             program (the World's, orunnersu's, orunnersj's), a function the regions write alike once, one they
             write otherwise as each region's own beside a function that runs the region's (game_region)

license:BSD-3-Clause

Usage: python tools/regions/merge.py [--out DIR]
Reads build/regions/world/src, build/regions/usa/src and build/regions/japan/src (tools/regions/build.py writes
them) and writes src/ (or DIR). In a file of functions, each function is compared without its comment: the same in
every region, it is written once as the World's; otherwise each region's is written as NAME_world, NAME_usa,
NAME_japan (static), and NAME runs the one of game_region's (REGION_WORLD, REGION_USA, REGION_JAPAN, game/region.h).
A function a region has written by hand (tools/regions/hand/REGION/NAME.c) is that region's. ram.h's numbers whose
values the regions differ in are the region's (a choice by game_region), and what only a region names is added;
table.c's registry of the program's tables holds every region's, a region's own at address 0 (the loader finds each
table by its name in the region's assets: runtime/src/assets.c). Everything else has to be the same in every region.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
REGIONS = ("world", "usa", "japan")
HAND = Path(__file__).resolve().parent / "hand"

FUNCTION = re.compile(r"^(?P<signature>[A-Za-z_][^\n;=]*?\b(?P<name>\w+)\((?P<params>[^)]*)\))\n\{\n.*?^\}\n",
                      re.M | re.S)


def split(text):
    """[(kind, name, comment, code)]: the file's top-level pieces, a function with its comment apart"""
    pieces, at = [], 0
    for match in FUNCTION.finditer(text):
        start = match.start()
        comment_start = start
        before = text[at:start]
        comment = ""
        found = re.search(r"(/\*(?:(?!\*/).)*\*/\n)$", before, re.S)
        if found:
            comment_start = start - len(found[1])
            comment = found[1]
        if text[at:comment_start]:
            pieces.append(("text", None, "", text[at:comment_start]))
        pieces.append(("function", match["name"], comment, match[0]))
        at = match.end()
    if text[at:]:
        pieces.append(("text", None, "", text[at:]))
    return pieces


def arguments(params):
    params = params.strip()
    if params in ("", "void"):
        return ""
    names = []
    for param in params.split(","):
        found = re.search(r"(\w+)\s*(\[[^]]*\])?\s*$", param.strip())
        names.append(found[1])
    return ", ".join(names)


def variants(name, comment, codes):
    """the C of a function the regions write otherwise: each region's, then the one that runs the region's"""
    match = FUNCTION.match(codes["world"])
    signature, params = match["signature"], match["params"]
    returns = signature[:signature.index(name + "(")].strip()
    out = []
    for region in REGIONS:
        code = codes[region]
        renamed = re.sub(rf"^([A-Za-z_][^\n;=(]*?)\b{name}\(", rf"static \g<1>{name}_{region}(", code, count=1,
                         flags=re.M)
        own_comment = codes.get(region + ":comment") or comment
        out.append(own_comment + renamed + "\n")
    call = f"{name}_%s({arguments(params)})"
    cases = []
    for region in REGIONS[1:]:
        if codes[region] == codes["world"]:
            continue
        cases.append(f"\tcase REGION_{region.upper()}:\n\t\t" +
                     (f"{call % region};\n\t\treturn;" if returns == "void" else f"return {call % region};"))
    body = "\tswitch (game_region)\n\t{\n" + "\n".join(cases) + "\n\tdefault:\n\t\t" + \
        (f"{call % 'world'};\n\t\treturn;" if returns == "void" else f"return {call % 'world'};") + "\n\t}\n"
    names = ", ".join(f"{name}_{region}" for region in REGIONS if region == "world" or codes[region] != codes["world"])
    out.append(f"/* {name}: the region's (game_region): {names} */\n{signature}\n{{\n{body}}}\n")
    return "".join(out)


def merge_functions(path, texts):
    pieces = {region: split(texts[region]) for region in REGIONS}
    world = pieces["world"]
    by_name = {region: {name: (comment, code) for kind, name, comment, code in pieces[region] if kind == "function"}
               for region in REGIONS}
    for region in REGIONS[1:]:
        if set(by_name[region]) != set(by_name["world"]):
            raise SystemExit(f"{path}: the functions of {region} are not the World's: "
                             f"{sorted(set(by_name[region]) ^ set(by_name['world']))}")
        texts_only = [code for kind, _, _, code in pieces[region] if kind == "text"]
        if texts_only != [code for kind, _, _, code in world if kind == "text"] and path != "table.c":
            raise SystemExit(f"{path}: {region}'s C outside its functions is not the World's")
    out, merged = [], []
    for kind, name, comment, code in world:
        if kind == "text":
            out.append(code)
            continue
        codes = {region: by_name[region][name][1] for region in REGIONS}
        for region in REGIONS:
            hand = HAND / region / f"{name}.c"
            if hand.exists():
                codes[region] = hand.read_text()
                found = re.search(r"^(/\*(?:(?!\*/).)*\*/\n)", codes[region], re.S)
                if found:
                    codes[region + ":comment"] = found[1]
                    codes[region] = codes[region][found.end():]
            elif region != "world" and by_name[region][name][0] != comment:
                codes[region + ":comment"] = by_name[region][name][0]
        if all(codes[region] == codes["world"] for region in REGIONS):
            out.append(comment + code)
        else:
            out.append(variants(name, comment, codes))
            merged.append(name)
    return "".join(out), merged


def merge_header(texts):
    """ram.h: the numbers the regions differ in made the region's; what only a region declares, added"""
    world = texts["world"].splitlines(keepends=True)
    defines = {}
    for region in REGIONS:
        for line in texts[region].splitlines():
            match = re.match(r"^#define (\w+) (0x[0-9A-F]+u|\d+u?)$", line)
            if match:
                defines.setdefault(match[1], {})[region] = match[2]
    out, seen = [], set()
    hand = HAND / "tables.txt"
    for line in (hand.read_text().splitlines() if hand.exists() else []):
        fields = line.split("#")[0].split()
        if len(fields) >= 2 and f"{fields[0]}_data;" not in texts["world"]:
            world = world[:-1] + [f"extern const void *{fields[0]}_data;\n",
                                  f"#define {fields[0]} ((const {' '.join(fields[1:])} *)({fields[0]}_data))\n"] + world[-1:]
    for line in world:
        match = re.match(r"^#define (\w+) (0x[0-9A-F]+u|\d+u?)$", line.rstrip("\n"))
        if match and len(set(defines[match[1]].values())) > 1 or (match and len(defines[match[1]]) < len(REGIONS)):
            values = defines[match[1]]
            choice = values["world"]
            for region in REGIONS[1:]:
                if region in values and values[region] != values["world"]:
                    choice = f"(game_region == REGION_{region.upper()} ? {values[region]} : {choice})"
            line = f"#define {match[1]} {choice}\n"
        out.append(line)
        if match:
            seen.add(match[1])
    # what only a region declares: after the World's line before it in that region's header
    for region in REGIONS[1:]:
        lines = texts[region].splitlines(keepends=True)
        for index, line in enumerate(lines):
            if line in texts["world"]:
                continue
            match = re.match(r"^#define (\w+) ", line)
            if match and match[1] in seen:
                continue
            if line in out:
                continue
            anchor = next((lines[back] for back in range(index - 1, -1, -1) if lines[back] in out), None)
            place = out.index(anchor) + 1 if anchor else len(out)
            out.insert(place, line)
            if match:
                seen.add(match[1])
    return "".join(out)


def merge_table(texts):
    """table.c: every region's tables in the registry (a region's own at address 0), every region's data pointers"""
    world = texts["world"]
    out = world
    for region in REGIONS[1:]:
        for line in texts[region].splitlines(keepends=True):
            if re.match(r"^const void \*\w+_data;$", line.strip()) and line not in out:
                anchor = re.search(r"^const void \*\w+_data;\n(?!const void)", out, re.M)
                out = out[:anchor.end()] + line + out[anchor.end():]
            match = re.match(r'^\t\{ "(\w+)", 0x[0-9A-F]+u, &(\w+)_data \},$', line.rstrip("\n"))
            if match and f'{{ "{match[1]}", ' not in out:
                last = list(re.finditer(r'^\t\{ "\w+", 0x[0-9A-F]+u, &\w+_data \},\n', out, re.M))[-1]
                out = out[:last.end()] + f'\t{{ "{match[1]}", 0x000000u, &{match[2]}_data }},\n' + out[last.end():]
            match = re.match(r"^\t\{ &(\w+)_data, ROM_RECORD_\w+ \},$", line.rstrip("\n"))
            if match and line not in out:
                last = list(re.finditer(r"^\t\{ &\w+_data, ROM_RECORD_\w+ \},\n", out, re.M))[-1]
                out = out[:last.end()] + line + out[last.end():]
    hand = HAND / "tables.txt"
    for line in (hand.read_text().splitlines() if hand.exists() else []):
        fields = line.split("#")[0].split()
        if len(fields) < 2 or f'{{ "{fields[0]}", ' in out:
            continue
        anchor = re.search(r"^const void \*\w+_data;\n(?!const void)", out, re.M)
        out = out[:anchor.end()] + f"const void *{fields[0]}_data;\n" + out[anchor.end():]
        last = list(re.finditer(r'^\t\{ "\w+", 0x[0-9A-F]+u, &\w+_data \},\n', out, re.M))[-1]
        out = out[:last.end()] + f'\t{{ "{fields[0]}", 0x000000u, &{fields[0]}_data }},\n' + out[last.end():]
    out = re.sub(r"const size_t game_table_count = \d+;",
                 f"const size_t game_table_count = {len(re.findall(chr(9) + r'{ \"', out))};", out)
    out = re.sub(r"const size_t game_record_table_count = \d+;",
                 f"const size_t game_record_table_count = {len(re.findall(r'^.{ &\w+_data, ROM_RECORD_', out, re.M))};", out)
    return out


def main():
    out_dir = ROOT / "src"
    if "--out" in sys.argv:
        out_dir = Path(sys.argv[sys.argv.index("--out") + 1])
    sources = {region: ROOT / "build" / "regions" / region / "src" for region in REGIONS}
    merged_all = []
    for path in sorted(sources["world"].rglob("*")):
        relative = path.relative_to(sources["world"])
        if path.is_dir() or relative.parts[0] == "sound" or relative.suffix not in (".c", ".h"):
            continue
        texts = {region: (sources[region] / relative).read_text() for region in REGIONS}
        if relative.name == "ram.h":
            text = merge_header(texts)
        elif relative.name == "table.c":
            text = merge_table(texts)
        elif all(texts[region] == texts["world"] for region in REGIONS) and not any(
                (HAND / region).glob("*.c") for region in REGIONS) or relative.suffix == ".h":
            if relative.suffix == ".h" and any(texts[region] != texts["world"] for region in REGIONS):
                raise SystemExit(f"{relative}: the regions' headers differ")
            text = texts["world"]
        else:
            text, merged = merge_functions(str(relative), texts)
            merged_all += [f"{relative}: {name}" for name in merged]
            if merged and '#include "game/region.h"' not in text:
                text = text.replace('#include "game.h"\n', '#include "game.h"\n#include "game/region.h"\n', 1)
        if relative.name == "ram.h" and "game_region" in text and '#include "game/region.h"' not in text:
            first = re.search(r"^#include .*\n", text, re.M)
            text = text[:first.end()] + '#include "game/region.h"\n' + text[first.end():]
        target = out_dir / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        if not target.exists() or target.read_text() != text:
            target.write_text(text)
    print(f"{out_dir}: {len(merged_all)} functions written by region")
    for line in merged_all:
        print("  " + line)


if __name__ == "__main__":
    main()
