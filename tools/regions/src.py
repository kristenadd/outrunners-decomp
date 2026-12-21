"""
Name:        src.py
Description: writes src/, the game's C for the three regions, from the ROM set and the symbols: tools/decompile.py
             on each region's program (the World's with symbols.txt; orunnersu's and orunnersj's in their own roots,
             tools/regions/region.sh), then tools/regions/merge.py

license:BSD-3-Clause

Usage: python tools/regions/src.py [ROM]
The ROM set needs the three regions' code chips (MAME keeps orunnersu's and orunnersj's in the World set's .zip, or
in their own .zip beside it). The result is the C in the repository, byte for byte.
"""
import os
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]


def main():
    source = str(Path(sys.argv[1]).resolve()) if len(sys.argv) > 1 else str(ROOT / "rom")
    environment = dict(os.environ, PYTHON=sys.executable)
    environment.pop("ORUNNERS_REGION", None)
    subprocess.run([sys.executable, str(ROOT / "tools" / "decompile.py"), source, "--out",
                    str(ROOT / "build" / "regions" / "world" / "src")], check=True, cwd=ROOT, env=environment)
    for region in ("usa", "japan"):
        subprocess.run([str(HERE / "region.sh"), region, sys.executable, "tools/decompile.py", source, "--out", "src"],
                       check=True, env=environment)
    subprocess.run([sys.executable, str(HERE / "merge.py")], check=True, cwd=ROOT, env=environment)


if __name__ == "__main__":
    main()
