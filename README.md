# bo1-360-nx

Call of Duty: Black Ops (Xbox 360, Title Update 11), statically recompiled for Windows PC: Zombies (with up to four
players in split screen) and Multiplayer.

> [!IMPORTANT]
> **No game data is included.** You need your own Xbox 360 disc image of Black Ops, its Title Update 11 package and
> (optionally) your DLC packages. Everything game-derived is made on your machine from your files and stays there.

## What you need

- **Windows 10/11 x64** with a DirectX 12 GPU and the
  [Microsoft Visual C++ x64 runtime](https://aka.ms/vs/17/release/vc_redist.x64.exe).
- **Git** and **Python 3** (nothing to install with pip).
- About **25 GB** of free disk space, with the extracted game.
- **Your game files**: the Black Ops disc image (`.iso`), the Title Update 11 package (`tu00000003_00000000`) and,
  if you have them, the DLC packages.

Everything else is downloaded by the scripts below.

## Folder layout

`<game>` is any folder, for example `D:\BlackOps`. Keep the names `dev` and `bo1-360-nx`.

```
<game>\                 game\  update\  user\   (your files)   + bo1zm.exe, bo1mp.exe after the build
<game>\dev\bo1-360-nx\  this repo
<game>\dev\tools\       build tools (step 3)
<game>\dev\work\        game code used by the code generator (filled in by step 4)
<game>\dev\out\         build folders
```

## Steps

In PowerShell. If Windows blocks the scripts, first run `Set-ExecutionPolicy -Scope Process Bypass`.

1. **Get the code**, from the `<game>` folder:
   ```powershell
   git clone https://github.com/raycekar/bo1-360-nx.git dev\bo1-360-nx
   cd dev\bo1-360-nx
   ```
2. **Extract your game files.** Skip this if you already have the `game`, `update` and `user` folders: copy them
   into `<game>`.
   ```powershell
   python tools\xiso_extract.py <disc.iso> ..\..\game
   python tools\inspect\stfs_extract.py <TU11 package> --out ..\..\update
   Move-Item ..\..\update\*.xexp ..\..\game
   python tools\install_dlc.py <folder with the DLC packages> --out ..\..\user --multiplayer   # only with DLC
   ```
   `default.xexp` and `default_mp.xexp` must be in `game\`, beside `default.xex` and `default_mp.xex`.
3. **Get the build tools** (LLVM, CMake, Ninja, Microsoft C++ runtime and Windows SDK files). The switch accepts
   Microsoft's license for those files.
   ```powershell
   .\tools\win\get_tools.ps1 -AcceptMicrosoftLicense
   ```
4. **Generate the C++ code** from your game files (the first run also downloads the SDK's libraries and builds the
   code generator):
   ```powershell
   .\tools\win\codegen.ps1
   ```
5. **Build** Zombies and Multiplayer and copy them to `<game>`:
   ```powershell
   .\tools\win\build.ps1 zm -Deploy
   .\tools\win\build.ps1 mp -Deploy
   ```
6. **Play**: `<game>\bo1zm.exe` (Zombies) or `<game>\bo1mp.exe` (Multiplayer). Settings are optional: copy
   `tools\pc\bo1zm.toml` / `bo1mp.toml` beside the exe and edit them.

**Later:** after changing the code only step 5 is needed. After switching branches, or a pull that changes `tools\`,
`sdk\` or a `.toml` in `zm\` or `mp\`, run step 4 again first (add `-Rebuild` when `sdk\` changed).

**Branches:** `main` is the 4-player split-screen build. `more-players` adds up to 8 players in Zombies over System
Link (experimental).

More on building and the test tools: [docs/building-windows.md](docs/building-windows.md). Cross-build from Linux:
[docs/building.md](docs/building.md).

## More

Status, playing, System Link and credits: [docs/status.md](docs/status.md). Settings and findings:
[docs/pc-port-notes.md](docs/pc-port-notes.md).

GPL-3.0 ([LICENSE](LICENSE)); third-party code and credits: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Call of Duty and Black Ops are trademarks of Activision Publishing, Inc. This project is not affiliated with or
endorsed by Activision or Microsoft.
