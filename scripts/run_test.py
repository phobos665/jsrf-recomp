"""Run the built game unattended: muted, minimized, scripted input,
against a mirror of the game folder so nothing it saves lands in the player's copy.

    py -3 scripts/run_test.py --seconds 120 --tag boot --dump 300
    py -3 scripts/run_test.py --seq "20000:start,25000:a" --tag menu -- RECOMP_FPS=5
    py -3 scripts/run_test.py --seq @scripts/mission.seq --tag m0220 -- RECOMP_JSRF_MISSION=0220

Everything goes in .pipeline/runs/<tag>/: run.log (stdout and stderr), frames/
(frame dumps, with --dump N every N swaps), saves/ (RECOMP_SAVE_DIR). The mirror
is .pipeline/mirror/: a junction to each folder of game/, hard links to its loose
files, a *copy* of TDATA (titles write to T:, and some read flag files there)
and an empty UDATA. The toolkit maps Partition1 (E:) to the game folder, so
RECOMP_SAVE_DIR alone does not protect UDATA saves: the mirror does. Without
--keep-saves both are reset, so every run is a first boot.

Extra NAME=VALUE arguments after -- are added to the environment. The last line
printed is always "RUN_DONE ..."; wait for it before reading run.log.
"""

import argparse
import ctypes
import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GAME = ROOT / "game"
MIRROR = ROOT / ".pipeline" / "mirror"
RUNS = ROOT / ".pipeline" / "runs"
# The CMake project is <name>_recomp; set this if the glob finds more than one.
EXE = next(iter(sorted((ROOT / "build" / "Release").glob("*_recomp.exe"))), None)

# A script that presses nothing for an hour. A connected pad is read by a
# background window too, and must never drive an unattended run: a script owns
# the pad. (One unscripted run walked a menu by itself and cleared the bindings.)
IDLE_SEQ = "3600000:back:1"

SAVE_DIRS = ("UDATA", "TDATA")


def is_link(p):
    return p.is_symlink() or (hasattr(os.path, "isjunction") and os.path.isjunction(p))


def make_mirror(keep_saves):
    MIRROR.mkdir(parents=True, exist_ok=True)
    for item in GAME.iterdir():
        if item.name.upper() in SAVE_DIRS:
            continue
        dst = MIRROR / item.name
        if dst.exists() or is_link(dst):
            continue
        if item.is_dir():
            subprocess.run(["cmd", "/c", "mklink", "/J", str(dst), str(item.resolve())],
                           check=True, stdout=subprocess.DEVNULL)
        else:
            try:
                os.link(item.resolve(), dst)
            except OSError:
                shutil.copy2(item, dst)
    if keep_saves:
        return
    for name in SAVE_DIRS:
        p = MIRROR / name
        # Real folders in the mirror only: never delete through a junction.
        if p.is_dir() and not is_link(p):
            shutil.rmtree(p)
    src_t = next((d for d in GAME.iterdir() if d.name.upper() == "TDATA" and d.is_dir()), None)
    if src_t is not None:
        shutil.copytree(src_t, MIRROR / "TDATA")
    (MIRROR / "UDATA").mkdir(exist_ok=True)


def already_running(exe):
    out = subprocess.run(["tasklist", "/FI", f"IMAGENAME eq {exe.name}"],
                         capture_output=True, text=True).stdout
    return exe.name.lower() in out.lower()


def keep_minimized(pid, stop):
    """Minimize each window the game opens, once, without giving it the focus.
    The game draws and dumps the same picture minimized. Once only, so somebody
    who restores the window to look at it is not fought over it."""
    from ctypes import wintypes
    user32 = ctypes.WinDLL("user32")
    proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.EnumWindows.argtypes = [proc, wintypes.LPARAM]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.IsIconic.argtypes = [wintypes.HWND]
    user32.ShowWindowAsync.argtypes = [wintypes.HWND, ctypes.c_int]
    done = {}

    def each(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and hwnd not in done and user32.IsWindowVisible(hwnd):
            if user32.IsIconic(hwnd):
                done[hwnd] = True
                print("window minimized", flush=True)
            else:
                user32.ShowWindowAsync(hwnd, 7)      # SW_SHOWMINNOACTIVE
        return True

    callback = proc(each)
    while not stop.wait(0.25 if done else 0.02):
        user32.EnumWindows(callback, 0)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--seconds", type=float, default=90)
    ap.add_argument("--tag", default=time.strftime("run-%H%M%S"))
    ap.add_argument("--seq", default=IDLE_SEQ, help="RECOMP_INPUT_SEQ, or @FILE to read it from a file")
    ap.add_argument("--dump", type=int, default=0,
                    help="dump a frame every N swaps (RECOMP_HLE_D3D8_DUMP)")
    ap.add_argument("--keep-saves", action="store_true",
                    help="keep the mirror's UDATA/TDATA from the run before")
    ap.add_argument("--exe", default=str(EXE) if EXE else None)
    ap.add_argument("env", nargs="*", help="NAME=VALUE after --")
    args = ap.parse_args()
    if args.seq.startswith("@"):
        args.seq = Path(args.seq[1:]).read_text(encoding="utf-8").strip()

    if not args.exe or not Path(args.exe).is_file():
        print("RUN_DONE not-started: no built executable (build first, or --exe)")
        return 1
    exe = Path(args.exe)
    if already_running(exe):
        # A second copy can fail to open archives the first holds unshared, and
        # may be the player's own session.
        print(f"RUN_DONE not-started: {exe.name} is already running")
        return 1

    make_mirror(args.keep_saves)
    out = RUNS / args.tag
    if out.exists():
        shutil.rmtree(out)
    (out / "saves").mkdir(parents=True)

    env = dict(os.environ)
    env.update({
        "RECOMP_MUTE": "1",
        "RECOMP_WINDOW_BACKGROUND": "1",
        "RECOMP_GAME_DIR": str(MIRROR),
        "RECOMP_SAVE_DIR": str(out / "saves"),
        "RECOMP_INPUT_SEQ": args.seq,
    })
    if args.dump:
        (out / "frames").mkdir()
        env.update({
            "RECOMP_HLE_D3D8_DUMP": str(out / "frames" / "f"),
            "RECOMP_HLE_D3D8_DUMP_EVERY": str(args.dump),
            "RECOMP_HLE_D3D8_DUMP_MINDRAWS": "1",
        })
    for kv in args.env:
        k, _, v = kv.partition("=")
        if k in ("RECOMP_MUTE", "RECOMP_WINDOW_BACKGROUND") and v != "1":
            print(f"refusing {k}={v}: unattended runs are always muted and in the background")
            continue
        env[k] = v

    log = out / "run.log"
    start = time.time()
    with open(log, "wb") as f:
        p = subprocess.Popen([str(exe)], cwd=str(exe.parent), env=env,
                             stdout=f, stderr=subprocess.STDOUT)
        stop = threading.Event()
        threading.Thread(target=keep_minimized, args=(p.pid, stop), daemon=True).start()
        try:
            code = p.wait(timeout=args.seconds)
            how = "exited"
        except subprocess.TimeoutExpired:
            p.kill()
            code = p.wait()
            how = "killed at the time limit"
        stop.set()
    print(f"RUN_DONE {how} code={code} after {time.time() - start:.0f}s log={log}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
