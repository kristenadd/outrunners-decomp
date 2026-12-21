"""
Name:        assets.py
Description: the program data of the regions whose code chips the player's ROM set has (orunnersu, orunnersj),
             beside the game's assets: assets/regions/REGION/data, which the game loads in place of the World's
             (runtime/src/assets.c: assets_load_region)

license:BSD-3-Clause

Usage: python tools/regions/assets.py --into ASSETS [ROM]
  ASSETS the game's assets' folder (build/bin/assets); ROM the set (rom/ by default)
The rest of the assets (the tiles, the sprites, the sound) are the same chips in every region: the World's. A
region's data is cut by its C (tools/decompile.py on its program, in build/regions/REGION/src), written here the
first time and again when what it is made from changes; the extractor runs in the region's own root
(tools/regions/region.sh) and takes again only what is out of date. A region whose chips the set has not is left out.
"""
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path[:0] = [str(ROOT / "tools")]
import orunners_rom as rom  # noqa: E402

REGIONS = ("usa", "japan")


def newest(paths):
    times = [path.stat().st_mtime for path in paths if path.exists()]
    return max(times) if times else 0


def inputs():
    """what a region's C is made from"""
    files = [ROOT / "symbols.txt", ROOT / "read_crossings.txt", ROOT / "tools" / "game_profile.py",
             ROOT / "tools" / "orunners_rom.py"]
    files += [path for path in HERE.rglob("*") if path.is_file() and "__pycache__" not in path.parts]
    files += [path for path in (ROOT / "tools" / "core").rglob("*.py")]
    return files


def run(region, *command):
    subprocess.run([str(HERE / "region.sh"), region, *command], check=True,
                   env=dict(os.environ, PYTHON=sys.executable))


def main():
    arguments = sys.argv[1:]
    if "--into" not in arguments:
        raise SystemExit(__doc__)
    into = Path(arguments[arguments.index("--into") + 1]).resolve()
    del arguments[arguments.index("--into"):arguments.index("--into") + 2]
    source = Path(arguments[0]).resolve() if arguments else ROOT / "rom"
    found, _ = rom.identify_set(source)
    for region in REGIONS:
        if not all(chip in found for chip in rom.REGIONS[region]):
            print(f"{region}: its code chips ({', '.join(rom.REGIONS[region])}) are not in {source}: left out")
            continue
        place = ROOT / "build" / "regions" / region
        table = place / "src" / "table.c"
        if not table.exists() or table.stat().st_mtime < newest(inputs()):
            print(f"{region}: its C (tools/decompile.py on its program)")
            run(region, sys.executable, "tools/decompile.py", str(source), "--out", "src")
            table.touch()
        print(f"{region}: its program data")
        run(region, "env", f"ORUNNERS_DECOMPILED_DIR={place / 'src'}", sys.executable, "extract_assets.py",
            "--only", "program_data", "--into", str(place / "assets"), str(source))
        target = into / "regions" / region / "data"
        if target.exists():
            shutil.rmtree(target)
        shutil.copytree(place / "assets" / "data", target)


if __name__ == "__main__":
    main()
