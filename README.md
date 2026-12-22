# bo1-360-nx

Call of Duty: Black Ops (Xbox 360, Title Update 11), statically recompiled for Windows PC: Zombies (with up to four
players in split screen) and Multiplayer.

> [!IMPORTANT]
> **No game data is included.** You need your own Xbox 360 disc image of Black Ops, its Title Update 11 package and
> (optionally) your DLC packages. Everything game-derived is made on your machine from your files and stays there.

## What you need

- **Windows 10/11 x64** to build and play, with a DirectX 12 GPU and the Microsoft Visual C++ 2015-2022 x64 runtime.
- **Linux x86-64 or WSL** for the code generator (it does not run on Windows yet).
- **Python 3** with `capstone` (`pip install capstone`) for the extraction tools.
- **LLVM/Clang 20 or newer, CMake 4.x and Ninja**, plus the MSVC CRT and Windows SDK laid out with `xwin`
  (you accept Microsoft's license). Exact versions and the `xwin` steps: [docs/building.md](docs/building.md#tools).

## Folder layout

```
<game>\                 the PC game folder: game\  update\  user\  (+ bo1zm.exe, bo1mp.exe after -Deploy)
<game>\dev\             "<dev>"
<dev>\bo1-360-nx\       this repo
<dev>\work\             load_tu11\ (default.xex, default_mp.xex + TU11 patches): game-derived, never committed
<dev>\tools\            llvm\  cmake\  ninja.exe  xwin-sdk\
```

## Steps

1. **Extract your game files** into `<game>`:
   ```
   python tools/xiso_extract.py <disc.iso> <game>/game
   python tools/inspect/stfs_extract.py <TU11 package> --out <game>/update
   python tools/install_dlc.py <folder of DLC packages> --out <game>/user --multiplayer   # optional DLC
   ```
   Copy `default.xex`, `default_mp.xex` and TU11's `.xexp` patches into `<dev>/work/load_tu11`.
2. **Build the host tools** (Linux/WSL): `tools/build_host_linux.sh` (the code generator `rexglue` and `xexdump`).
3. **Generate the C++** (Linux/WSL): `zm/codegen.sh` (Zombies) and `mp/codegen.sh` (Multiplayer). Output:
   `zm/generated/` and `mp/generated/`, ignored by git.
4. **Build on Windows** (PowerShell, from the repo):
   ```
   .\tools\win\build.ps1 zm -Deploy
   .\tools\win\build.ps1 mp -Deploy
   ```
   A full build takes a few minutes; `-Deploy` copies the exe and DLLs into `<game>`. Options: `-Jobs N`,
   `-March x86-64-v2` (CPUs without AVX2), `-Reconfigure`, `-Game <folder>`.
5. **Run** `<game>\bo1zm.exe` (Zombies) or `<game>\bo1mp.exe` (Multiplayer). Settings go in `bo1zm.toml` /
   `bo1mp.toml` beside the exe; a commented template is in `tools/pc/`.

The whole build can also run on Linux as a cross-build: [docs/building.md](docs/building.md). Windows details and
test tools: [docs/building-windows.md](docs/building-windows.md).

## More

Status, playing, System Link and credits: [docs/status.md](docs/status.md). Settings and findings:
[docs/pc-port-notes.md](docs/pc-port-notes.md).

GPL-3.0 ([LICENSE](LICENSE)); third-party code and credits: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Call of Duty and Black Ops are trademarks of Activision Publishing, Inc. This project is not affiliated with or
endorsed by Activision or Microsoft.
