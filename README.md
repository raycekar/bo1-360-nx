# bo1-360-nx

**Call of Duty: Black Ops (Xbox 360, Title Update 11), statically recompiled for Windows PC.**
Focus: Zombies with **four-player local split screen**, and Multiplayer. Campaign is out of scope for now.

> [!IMPORTANT]
> **No game data is included, and none ever will be.** You need your own Xbox 360 copy of Black Ops, its Title
> Update 11 and (optionally) your DLC packs. Everything game-derived is built on your machine from your files.

## Status

- **Zombies** (`zm/`, TU11 `default.xex`): every map plays; solo a steady 60 fps. **Split screen for 3 and 4 players
  works** (the 360 allowed 2). 4 players on an RTX 3060 laptop / Ryzen 7 5800H: Kino, Nacht, Verruckt, Der Riese,
  Moon and Shangri-La 58-60 fps; Five 55-58; Shi No Numa 52-53; Ascension 38-42; Call of the Dead 31-34.
- **Multiplayer** (`mp/`, `default_mp.xex`): plays; solo 58-60 fps, 4-player split screen ~25 fps.
- **System Link** works: two copies on one PC share a lobby for minutes and play a match together. Two PCs on a LAN
  and internet play with a join code are in, not yet tested.
- **Port extras**: graphics presets (lowest to ultra), god mode, "BUILDING SHADERS" text. Zombies: Options >
  PC PORT SETTINGS in the game's own menus: graphics preset (main menu and in a match, kept), and in a match (pause >
  Options) god mode, infinite ammo, field of view, move speed, jump height, unlimited sprint, third person (per game).

Details, settings and findings: [docs/pc-port-notes.md](docs/pc-port-notes.md). Research:
[docs/4p-zombies-research.md](docs/4p-zombies-research.md).

Building: [docs/building-windows.md](docs/building-windows.md) (native Windows) or [docs/building.md](docs/building.md)
(Linux cross-build).

## Playing

- Build it from your own game files ([docs/building-windows.md](docs/building-windows.md)), then run `bo1zm.exe`
  (Zombies) or `bo1mp.exe` (Multiplayer). The menus switch between them.
- Settings go in `bo1zm.toml` / `bo1mp.toml` next to the exe (a commented template is in `tools/pc/`), or on the
  command line as `--name=value`. The full list: [docs/pc-port-notes.md](docs/pc-port-notes.md).
- Controllers 1-4 are players 1-4; keyboard and mouse are player 1. Players 2-4 press A in the split-screen lobby (pick the map first:
  changing it drops the players who joined).
- The first start builds shaders ("BUILDING SHADERS" at the top); short hitches then are normal and go away.
- **System Link, two PCs on one network**: each PC uses its own copy and its own `user\` folder (the folder holds a
  random console id made on first start; do not copy it between PCs). Allow the exe through the firewall when
  Windows asks. One player picks System Link > Create Game, the other System Link > Join Game.
- **Internet** (not yet tested): the host sets `bo1_online = "host"` and reads the join code from the window at the top
  left; the other player sets `bo1_online = "XXXX-XXXX"`. Then both use System Link as above.
- **Two copies on one PC** (testing): give them different addresses and user folders, for example
  `--net_lan_address=127.0.0.3` and `--net_lan_address=127.0.0.2 --user_data_root=<game>/user2`, both with
  `--net_system_link_peers=127.0.0.2,127.0.0.3`. Never 127.0.0.1. `tools/win/tests/zm_link_big.ps1` does this.

## Based on

- [bo2-360-nx](https://github.com/AlvaroEPena/bo2-360-nx) by AlvaroEPena: the approach, its modified ReXGlue SDK
  (`sdk/`) and tools. GPL-3.0.
- [ReXGlue SDK](https://github.com/rexglue/rexglue-sdk), built on [Xenia](https://github.com/xenia-project).
- [LucioXerus/bo1-recomp](https://github.com/LucioXerus/bo1-recomp) and its SDK fork: the frame-pacing approach and
  two vertex-upload changes (MIT / BSD-3-Clause, marked in the code).

See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). Call of Duty and Black Ops are trademarks of Activision
Publishing, Inc. This project is not affiliated with or endorsed by Activision or Microsoft.

## License

GPL-3.0 ([LICENSE](LICENSE)).
