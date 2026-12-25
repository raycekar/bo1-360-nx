# Building and testing on Windows

`setup.bat` ([README](../README.md)) does everything; this page is for working on the port. It runs these scripts in
`tools\win\`, which also work one by one, in Windows PowerShell 5.1 or PowerShell 7:

| Script | What it does |
|---|---|
| `setup.ps1` | all of it; skips what is done (`-CheckOnly`: only look at the game files) |
| `get_tools.ps1` | portable Python 3.13.5, LLVM 23.1.5, CMake 4.4.5, Ninja 1.13.2, Windows SDK 10.0.26100 + CRT 14.44 |
| `..\import_game.py` | finds the game files by content, checks their versions, lays out `game\`, `update\`, `user\` |
| `codegen.ps1` | the SDK's libraries, the code generator, then `zm\generated\` and `mp\generated\` |
| `build.ps1` | builds one game and copies it to the game folder |

## Test on GitHub

`.github\workflows\setup.yml` runs `setup.bat -WithoutGame` on a clean Windows PC of GitHub's: weekly, after changes to
the setup or the engine, and by hand (Actions > Setup test > Run workflow). It downloads everything, builds the code
generator and the engine, and tests the game file detection with made-up files (`tools\tests\test_import.py`). It cannot
convert or build the games. Nothing it builds is kept or published.

## Layout

`tools\win\layout.ps1` decides it. In a downloaded or cloned project everything is inside the project's folder:

```
game_files\     your files (never changed)
BlackOps\       the game: game\  update\  user\  logs\  bo1zm.exe  bo1mp.exe     "<game>" below
build\          tools\  work\  out\  logs\ (one log per setup step)              "<dev>" below
```

The older development layout is used when the repo is in a folder named `dev` that has `tools\llvm`: then `<dev>` is
that folder and `<game>` is the folder above it. The test scripts in `tools\win\tests\` need this layout.

## Generate

```
.\tools\win\codegen.ps1 [zm|mp] [-Rebuild] [-Jobs N]
```

Writes `zm\generated\` and `mp\generated\` (never in git) and applies the fix-ups in `tools\` to them; logs:
`zm\codegen.log`, `mp\codegen.log`. Without a target it does both. Run it again after a change in
`zm\*.toml` / `mp\*.toml`, `tools\party_sites.txt` or `tools\party_widen.py`, so also after switching between `main`
and `more-players`; with `-Rebuild` after a change in `sdk\src\codegen` or `sdk\src\rexglue`.

A full build takes 3-10 minutes per game on an 8-core laptop, an incremental one 5-60 s.

## Build

```
.\tools\win\build.ps1 zm -Deploy        # Zombies; -Deploy closes a running game and copies exe, DLLs and PDBs
.\tools\win\build.ps1 mp -Deploy        # Multiplayer
  -Jobs N  -March x86-64-v3|x86-64-v2  -Reconfigure  -Game <folder>
```

PDBs (line tables) are built for the exe and the DLLs, so the host profiler and crash tools can name functions.

## Run and drive the game without a person

```
.\tools\win\run.ps1 zm -Pads 4 [-Pipe bo1ctl] [-Extra '--cvar=value', ...] [-Keep]
```

`-Pads N` adds N virtual controllers (`input_script_pads`); they are players 1..N, ahead of any real pad. Each copy
listens on `\\.\pipe\<Pipe>`. `tools\win\bo1ctl.py` talks to it:

```
py -I tools\win\bo1ctl.py [--pipe NAME] press <pad> A|B|X|Y|START|BACK|UP|DOWN|LEFT|RIGHT|LB|RB|LS|RS[+...] [ms]
                                         stick <pad> L|R <x> <y> <ms>      trig <pad> L|R <ms>
                                         run <script.txt>                   raw <pipe command>
```

Pipe commands (`raw ...`):

| Command | What it does |
|---|---|
| `pad <i> <hex buttons> <lt> <rt> <lx> <ly> <rx> <ry>` | Set a virtual pad |
| `shot <file.png>` | Save the last game frame (works with the desktop locked; overlays not included) |
| `cmd <console line>` | Run a game console line on the main thread (Zombies) |
| `dvar <name>` | A dvar's value, reset value and flags (Zombies) |
| `find <text>` / `findptr <hex>` / `peek <hex> <n>` | Search and dump guest memory (Zombies, research) |
| `ping` | `pong` |

Test scripts in `tools\win\tests\`: `zm_solo_kino.txt` (launch to a Kino match), `zm_move_shoot.txt`, `zm_3p_kino.txt`,
`zm_4p_kino.txt`, `zm_systemlink.txt`, `mp_split.txt`, and PowerShell drivers `measure_4p.ps1` (4-player frame
rate on Kino), `measure_4p_maps.ps1` (4-player frame rate on any maps, intro movies skipped), `measure_mp.ps1` (Multiplayer split screen on Array), `zm_map_tour.ps1`
(every Zombies map, god mode, 5 frames each), `zm_link_two.ps1` (two copies over System Link on one PC, then a match)
and `zm_link_big.ps1` (the same with several local players per copy; `-HoldS 240` stays in the lobby 4 minutes).

The first start with a new user folder shows the safe-area / brightness wizard; the scripts expect it done.
