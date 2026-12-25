<p align="center">
  <img src="docs/art/banner.svg" alt="Cold Boot: a console disc, brought in from the cold" width="100%">
</p>

<p align="center">
  <a href="https://github.com/raycekar/bo1-360-nx/actions/workflows/setup.yml"><img src="https://github.com/raycekar/bo1-360-nx/actions/workflows/setup.yml/badge.svg?branch=main" alt="Setup test"></a>
  <img src="https://img.shields.io/badge/Windows-10%20%7C%2011-f2a33a" alt="Windows 10 and 11">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-b3965e" alt="License: GPL-3.0"></a>
</p>

<p align="center">
  <b>Cold Boot is Call of Duty: Black Ops (Xbox 360), statically recompiled into a native Windows program.</b><br>
  You bring your own game files; your PC builds the rest.
</p>

<p align="center">
  <a href="#setup">Setup</a> · <a href="#what-you-get">What you get</a> · <a href="#how-it-works">How it works</a> ·
  <a href="docs/status.md">Status and playing</a>
</p>

> [!IMPORTANT]
> **No game data is included.** You need your own Xbox 360 disc image of Black Ops, its Title Update 11 package and
> (optionally) your DLC packages. Everything game-derived is made on your machine from your files and stays there.

## What you get

| | |
|---|---|
| 🧟 **Zombies** | Every map plays, solo at a steady 60 fps |
| 🎮 **Split screen for 4** | Up to four players on one PC in Zombies and Multiplayer; Zombies on the console stopped at two |
| 🎯 **Multiplayer** | Plays solo and in split screen |
| 🔗 **System Link** | Two copies share a lobby and a match (tested on one PC so far) |
| ⚙️ **PC settings in the game's menus** | Graphics presets from lowest to ultra, field of view and just-for-fun options in Zombies |

The campaign is not part of this project for now. Frame rates per map: [docs/status.md](docs/status.md).

## Setup

<img src="docs/art/steps.svg" alt="1. Download the project. 2. Add your game files. 3. Double-click setup.bat." width="100%">

1. **Download** this project: green **Code** button > **Download ZIP**, and unzip it into a short path such as
   `C:\BlackOpsPort`.
2. **Put your game files** in the `game_files` folder:
   - the Black Ops disc: the `.iso`, or the folder extracted from it
   - Title Update 11: the `tu00000003_00000000` file, or the files extracted from it
   - optional: your DLC packages
3. **Double-click `setup.bat`** and answer its one question (Microsoft's license for the build tools).

After 30-60 minutes, start the game with **Play Zombies** or **Play Multiplayer** in the same folder.

You need Windows 10 or 11 (64-bit), a DirectX 12 graphics card, an internet connection and about 25 GB of free disk
space. The tools it downloads stay inside the project's folder; only the Microsoft Visual C++ runtime is installed in
Windows, if your PC does not have it. If something goes wrong, the window says what; run `setup.bat` again and it goes
on from there. If Windows warns about `setup.bat` because it came from the internet, choose to run it anyway.

**Update to a newer version:** unzip it over the old folder and run `setup.bat` again.

## How it works

```mermaid
flowchart LR
  A["Your game files"] --> B["Code converter"] --> C["C++ code"] --> D["Compiler"] --> F["Native PC game"]
  E["Open-source engine layer<br>graphics, sound, input"] --> D
```

This is not an emulator that translates the game while it runs. The console program is converted to C++ once, on your
PC, and compiled into an ordinary Windows program. An open-source layer stands in for the console's graphics, sound and
controllers.

## More

Building by hand, test tools and the development setup: [docs/building-windows.md](docs/building-windows.md).
Cross-build from Linux: [docs/building.md](docs/building.md). The `more-players` branch adds up to 8 players in
Zombies over System Link (experimental).

Status, playing, System Link and credits: [docs/status.md](docs/status.md). Settings and findings:
[docs/pc-port-notes.md](docs/pc-port-notes.md).

The artwork on this page was drawn for this project and contains nothing from the game.

GPL-3.0 ([LICENSE](LICENSE)); third-party code and credits: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Call of Duty and Black Ops are trademarks of Activision Publishing, Inc. This project is not affiliated with or
endorsed by Activision or Microsoft.
