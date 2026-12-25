# bo1-360-nx

Call of Duty: Black Ops (Xbox 360, Title Update 11), statically recompiled for Windows PC: Zombies (with up to four
players in split screen) and Multiplayer.

> [!IMPORTANT]
> **No game data is included.** You need your own Xbox 360 disc image of Black Ops, its Title Update 11 package and
> (optionally) your DLC packages. Everything game-derived is made on your machine from your files and stays there.

## Setup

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

## More

Building by hand, test tools and the development setup: [docs/building-windows.md](docs/building-windows.md).
Cross-build from Linux: [docs/building.md](docs/building.md). The `more-players` branch adds up to 8 players in
Zombies over System Link (experimental).

Status, playing, System Link and credits: [docs/status.md](docs/status.md). Settings and findings:
[docs/pc-port-notes.md](docs/pc-port-notes.md).

GPL-3.0 ([LICENSE](LICENSE)); third-party code and credits: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Call of Duty and Black Ops are trademarks of Activision Publishing, Inc. This project is not affiliated with or
endorsed by Activision or Microsoft.
