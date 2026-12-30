# jsrf-recomp: working context

Jet Set Radio Future as a native program, on the xboxrecomp toolkit (the
`xboxrecomp/` submodule). Read `xboxrecomp/CLAUDE.md` for the toolkit, and
`xboxrecomp/docs/technical/third-title-jsrf.md` for how this game was brought up:
that document is the detailed record and is not repeated here. The game was
`titles/jsrf` in the toolkit until December 2026.

## Toolkit or here?

A change with no fact about this game goes in the toolkit: a lifter fix, a D3D8
or DirectSound replacement, a kernel call, a renderer rule. Make it on a branch
in `xboxrecomp/`, get it onto the toolkit's `main`, then pin that commit here.
Changes to what Windows does need a TimeSplitters 2 and BLiNX regression first
(`scripts/regress.py` in the toolkit).

Overrides, seeds and symbols stay here. Overrides go only in
`src/recomp_manual.c`, each with its reason: the lifter reads that file to decide
which functions not to generate.

## The title

| | |
| --- | --- |
| Title ID | `5345000A`, certificate region 7 (all) |
| `default.xbe` | SHA-1 `7458ade537ded597f03b3d68dc09b534c3cd83ed` |
| XDK | 4134, plain D3D8 |
| Entry point | `0x00148023` |
| Saves | `game/UDATA/5345000a/<folder>/JSRFDATA.SAV` |
| Settings | `%APPDATA%\xboxrecomp\titles\5345000A.conf` |

## Build

`py -3 scripts/build.py`; `--relift` after a toolkit change, `--relift --from
disasm` after a seed change (later stages do not see new seeds). Never commit
`src/recomp/`: it is the game's code, translated.

## Running it unattended

`py -3 scripts/run_test.py` runs it muted, behind other windows, on a mirror of
`game/` so it cannot touch real saves. Output is in `.pipeline/runs/<tag>/`.

- `RECOMP_JSRF_MISSION=0220` makes New Game start mission `mssn0220`. A number
  that is not on the disc (0650) waits for ever.
- `RECOMP_JSRF_SAVE_ANYWHERE=1` enables Save in the pause menu away from a marker.
- `scripts/mission.seq` skips the logos, starts New Game and then skates about:

  ```
  py -3 scripts/run_test.py --seconds 62 --dump 150 --seq @scripts/mission.seq \
      -- RECOMP_FPS=5 RECOMP_WIDESCREEN=1 RECOMP_JSRF_MISSION=0220
  ```

  The mission starts about 22 s in. Check for `[JSRF] mission 0220` in the log
  before believing a frame rate: a script that is late sits on the title screen,
  which also runs at 60.

## Widescreen and frame rate

- The game has no 16:9 mode. `HOR_PLUS REGISTER AUTO` (CMakeLists.txt) plus the
  camera override in `src/recomp_manual.c` open the view sideways. Menus and
  loading screens are deliberately 4:3 between bars: they place 3D models over
  2D art and come apart when widened.
- The HUD goes to the edges of the wide picture (`src/recomp_manual.c`, "The HUD
  at the edges of a wide picture"): the life bar, spray can, boost gauge and the
  column under them right; trick names, scores and counters left. Dialogue,
  subtitles and anything not listed there stay centred. Split screen is left
  alone. `RECOMP_JSRF_HUD=centre` turns it off.
- To find the code behind another piece of 2D: `RECOMP_JSRF_UI_SITES=1` with
  `RECOMP_D3D8_2D_TAGS=1`, and `d3d8_replay --each-tag` on a frame capture. All
  text is drawn in one go, so a string is placed where it is queued.
- The column under the life bar (`sub_00102DB0`, `sub_00103AE0`, `sub_001040B0`)
  and the counter `sub_00104AB0` were placed from their coordinates in the game's
  data; no mission tried has shown them yet.
- Frame dumps (`--dump`) cost about a frame each on this PC. Measure the frame
  rate without them.
- The game runs at 60. Above that is frame interpolation
  (`RECOMP_FRAME_INTERP=2`), which needs a display faster than 60 Hz to show.
- Guest threads run one at a time (`recomp_title_threads(ONE_AT_A_TIME)`): the
  CRI sound library's lock froze missions without it.

## Not checked

A full playthrough, a VS match (needs a second pad), bosses, sound by ear, and a
save copied from a real console. The toolkit's `XboxSignatureKey` is all zeros
and this game imports it and `XboxHDKey`, so such a save may be refused.
