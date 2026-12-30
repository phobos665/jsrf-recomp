"""Bring a save from a real Xbox into this build.

    py -3 scripts/import_save.py 5345000a            # E:\\UDATA\\5345000a off the console
    py -3 scripts/import_save.py 5345000a --into <game folder>

JSRFDATA.SAV starts with 20 bytes of HMAC-SHA1 over the rest, under a key the
console's kernel makes for each game. The toolkit has no such key and gives the
game zeros, so the game refuses a console's save and a console would refuse this
build's. This copies the save and signs the copy with zeros. Nothing in the save
is tied to one console, and the folder given is only read.

A save already in the game folder is not replaced without --replace, and then it
is kept beside it as JSRFDATA.SAV.<time>.bak.
"""

import argparse
import hashlib
import hmac
import shutil
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SIZE = 41088
SAVE = "JSRFDATA.SAV"


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("source", type=Path, help="the console's UDATA/5345000a folder")
    ap.add_argument("--into", type=Path, default=ROOT / "game", help="the game folder (default: game/)")
    ap.add_argument("--replace", action="store_true", help="replace a save that is there, keeping a backup")
    args = ap.parse_args()

    saves = sorted(args.source.glob(f"*/{SAVE}"))
    if not saves:
        print(f"no <folder>/{SAVE} in {args.source}")
        return 1
    if not (args.into / "default.xbe").is_file():
        print(f"{args.into} is not the game folder: it has no default.xbe")
        return 1
    # Look at everything before writing anything.
    todo = []
    for src in saves:
        data = src.read_bytes()
        dst = args.into / "UDATA" / "5345000a" / src.parent.name / SAVE
        if len(data) != SIZE or data[20:24] != b"JSRF":
            print(f"{src} is not a Jet Set Radio Future save")
            return 1
        if dst.exists() and not args.replace:
            print(f"{dst} is already there: --replace replaces it and keeps a backup")
            return 1
        todo.append((src, dst, hmac.new(bytes(16), data[20:], hashlib.sha1).digest() + data[20:]))
    for src, dst, data in todo:
        dst.parent.mkdir(parents=True, exist_ok=True)
        if dst.exists():
            backup = dst.with_name(f"{SAVE}.{time.strftime('%Y%m%d-%H%M%S')}.bak")
            shutil.copy2(dst, backup)
            print(f"kept the old save as {backup}")
        # What the dashboard shows for the save and the game, where missing.
        for extra in [*src.parent.glob("*.xbx"), *args.source.glob("*.xbx")]:
            to = args.into / "UDATA" / "5345000a" / extra.relative_to(args.source)
            if not to.exists():
                shutil.copy2(extra, to)
        dst.write_bytes(data)
        print(f"imported {dst}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
