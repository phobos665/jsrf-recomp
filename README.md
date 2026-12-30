# jsrf-recomp

Jet Set Radio Future (Xbox) as a native Windows program. It is built from **your
own copy of the game**: the game's code is translated to C on your machine and
compiled against the [xboxrecomp](https://github.com/phobos665/DirectXbox-Recomp)
toolkit. No game code or data is in this repository.

Status: missions play at 60 fps with sound, in 4:3 or widescreen. It has not been
played through yet; see [Status](#status).

## What you need

- Windows 10 or 11, 64-bit
- Visual Studio 2022 with the **Desktop development with C++** workload
- [CMake](https://cmake.org/download/) 3.20 or newer, on PATH
- Python 3.10 or newer, with `capstone`: `py -3 -m pip install capstone`
- Git
- **Jet Set Radio Future**, extracted from your disc. The build checks
  `default.xbe` and warns if it is a different version; see
  [Other versions](#other-versions).

## Build

```bat
git clone --recursive https://github.com/phobos665/jsrf-recomp.git
cd jsrf-recomp
```

Copy the extracted disc into a folder called `game`, so that `game\default.xbe`
exists with `Media\` beside it. Then:

```bat
py -3 scripts/build.py
```

The first run translates the game and then compiles it. Later runs only
recompile. It makes:

```text
build\Release\jsrf_recomp.exe             the game
build\Release\jsrf_recomp_launcher.exe    settings window, then starts the game
```

If you cloned without `--recursive`: `git submodule update --init --recursive`.

## Play

Run `jsrf_recomp_launcher.exe` to choose settings and play, or `jsrf_recomp.exe`
to start straight away. Widescreen, internal resolution and frame interpolation
are in the launcher.

| Key | Does |
| --- | --- |
| F9 | show or hide the frame rate |
| F10 | step the frame cap: adaptive, 60, 30, off |
| F11 | save a screenshot and a capture of the frame, beside the executable, for bug reports |

An Xbox or XInput controller works as itself. Rebind it or the keyboard in the
launcher's Input tab.

**Where things are kept:**

- Saves: `game\UDATA\5345000a\`
- Settings: `%APPDATA%\xboxrecomp\titles\5345000A.conf` (the launcher writes it)
- Controls: `%APPDATA%\xboxrecomp\input_bindings.json`
- Log: `build\Release\jsrf_recomp.log`, when started without a console

## Status

Works: start-up, the title screen, New Game, 18 missions tried with scripted
input, the pause menu, map, notebook and Change Characters, and saving and
loading. Widescreen with the HUD at the edges of the picture, 2x and 3x frame interpolation, and 2x and 4x internal
resolution.

Not checked: a full playthrough, a VS match (it needs a second controller), boss
fights, sound by ear, and saves copied from a real Xbox.

## Other versions

`config/seeds.json` and `config/xdk_symbols.json` are addresses inside one
`default.xbe` (SHA-1 `7458ade537ded597f03b3d68dc09b534c3cd83ed`). Another
release may need its own, and the build warns when the file differs.

## Updating

```bat
git pull
git submodule update --recursive
py -3 scripts/build.py --relift
```

## Problems

- **"no default.xbe in ..."**: the disc contents are not in `game\`.
- **Black window, nothing happens**: read `build\Release\jsrf_recomp.log`.
- **A rendering bug in one place**: press F11 there and attach the `.bmp` it
  writes to an issue. The `.d3dcap` beside it holds game textures and models, so
  do not post that one publicly.

## Legal

You need your own copy of Jet Set Radio Future. Do not share `game\`,
`src\recomp\` (it is translated game code) or anything under `build\`. This
repository and xboxrecomp contain no game code or assets.
