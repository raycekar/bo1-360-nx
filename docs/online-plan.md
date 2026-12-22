# Online co-op: research and plan

Goal: play BO1 Zombies (and later Multiplayer) with friends over the internet, the way bo2-360-nx does: an ordinary
**System Link** game, made reachable over the internet with an 8-character join code.

## What BO1 does (TU11, both executables)

- Classic IW-engine networking: `getinfo` broadcasts, `infoResponse` replies, `xnaddr` in the connect string, and
  `net_port` / `net_ip` dvars. The menus have a System Link lobby (`menu_systemlink_lobby`), and the party code has
  `party_host`, `party_hostname`, `party_connectToOthers` and `party_connectTimeout`.
- `net_port` is registered with **default 1000**, range 0..65535 (Zombies `0x823ACE4C`, MP `0x824091D4`), the same
  as BO2. Discovery broadcasts go out from the game's System Link socket.
- Zombies System Link existed on the 360, so no Live-only gate is expected. `party_maxplayers` is 4 in Zombies.

## What the SDK already does (no game code needed)

From bo2-360-nx's SDK, which this repo uses (`sdk/src/system/xsocket.cpp`, `online_link.cpp`, `online_relay.cpp`):

- **System Link on a LAN**: each PC gets an XNADDR built from its LAN address and its own XUID. Guest ports below
  1024 move up by `net_system_port_offset` (30000), so BO1 uses **UDP 31000** (and the ones next to it).
- **Internet**: `rex::system::online::Start(Role::kHost | kJoin, ip)` prepares a session in the background:
  1. UPnP port forwarding
  2. a STUN public address
  3. hole punching through public MQTT brokers
  4. manual forwarding of UDP 31000-31002 as the last resort

  While online, XNADDRs carry the public address, and a joiner's System Link search broadcast also goes to the host
  of the join code (`xsocket.cpp` ~604). So **the game's own System Link lobby finds the remote host**.
- Join code: 8 Crockford base32 characters (the host's public IPv4 address and a CRC-8), `rex/system/join_code.h`.

## What BO1 still needs (the game side)

bo2-360-nx drives this from new pages in BO2's Lua menus. BO1's menus are `.menu` files, and editing them is more
work, so the plan uses the port's own UI:

1. **Settings, first version (done, `common/bo1_online.cpp`, both games)**: `bo1_online = "host"` or
   `bo1_online = "XXXX-XXXX"` in `bo1zm.toml` / `bo1mp.toml`. `OnPostSetup` calls `online::Start`; a status window
   (top left, no input) shows the state, the router result and, for the host, the join code, and closes 30 s after
   the session is ready (a dialog that stays open makes the presenter paint from the UI thread: see rex_app.cpp).
   The log has the same lines (`bo1 online: ...`, `JOIN CODE ...`). `OnShutdown` removes the UPnP forwarding.
   The players then use the game's normal **System Link** menu.
2. **Then an in-game panel**: an ImGui window from the SDK (`OnCreateDialogs`), opened by a key, with Host / Join /
   Stop, the code, and the checklist that `online::Current()` reports (router, public address, relay peers).
3. Optional: menu items in the System Link lobby (patch the `.menu` assets after load, as the script patcher does for
   GSC).

## Game-side findings (static, 2026-11-27)

- Zombies System Link runs `xsignin ; systemlink 1 ; splitscreen 0 ; party_maxlocalplayers 2` and opens
  `menu_systemlink_lobby` (`xstartpartyhost`, start with `xpartygo`). With the 4-player hook, `party_maxlocalplayers`
  stays at the port's value, so a PC can bring 2+ local players into a System Link lobby; `party_maxplayers` (4) caps
  the total (free-slot code `sub_8232E1B8` / `sub_8232E268`).
- The online menus run `xsigninlivenoguests`: Xbox Live play is not a target; System Link is.

## Risks and checks

- The order on both sides: the host starts online mode **before** it opens the System Link lobby. The joiner starts
  it before searching.
- Cross-play with bo2-360-nx is not possible (a different game).
- The per-console XUIDs come from `user\console_id.txt`, a random id made on the first start (`kernel_state.cpp`
  ConsoleId). The sync never copies it (it is not in the manifest), so each PC gets its own. Copying a whole game
  folder from one PC to another would copy it too: delete it on the second PC.
- Test order: first two PCs on one LAN (System Link only), then over the internet with the join code.

## Network imports and stubs (static, 2026-11-27)

ZM imports 20 `NetDll_*` functions. All are real in the SDK except three stubs. A stub leaves r3 as it is, and the
game's wrappers (`0x8252CB88`..`0x8252CCD0`) pass `caller = 1` in r3, so a stub "returns" 1 (`ERROR_INVALID_FUNCTION`).

| Import | Caller | What the game does with a stub | Fix |
|---|---|---|---|
| `XNetServerToInAddr` | `0x821F1880` | checks `== 0`, takes the failure path | none needed |
| `XNetQosGetListenStats` | `0x82461944` (before `XNetQosListen`) | ignores the result; the stats stay unset | zero the counters, return 0 |
| `XNetQosLookup` | `0x8247385C` (party probe; checks the result) and `0x82314F44` (ZM `xstart`) | `xstart` ignores the result, reads `*ppxnqos` (stack garbage) and polls `count_pending` | allocate an `XNQOS`: every target COMPLETE, not contacted; set the event; return 0 |

`XNetQosLookup` has 13 arguments; the last 5 are on the guest stack at `r1 + 0x54 + 8*(i-8)` (checked in the wrapper
`0x8252CC30`, which copies them from its caller's frame).

## Zombies <-> Multiplayer switch

On the 360 the menus relaunch the other executable: ZM calls `XamLoaderLaunchTitle("default_mp.xex")` at
`0x823D6754` (menu path) and in `xstart` (`0x82314FF8`, after the QoS lookup above); MP launches `default.xex`
(`0x82242DDC`, `0x82574110`). The SDK only stored the path and ended the title, so the game stopped with an open
window. Fix: SDK cvar `launch_title_map` (`default_mp.xex=bo1mp.exe;default.xex=bo1zm.exe`, set by both apps) starts the
other PC exe from the same folder and ends this process. Launch data (party state) is not carried over.

## Two copies on one PC: never 127.0.0.1 (2026-11-28)

The SDK's XNetInAddrToXnAddr maps 127.0.0.1 (INADDR_LOOPBACK) to this console's own XNADDR. A host at 127.0.0.1 therefore looks like the joiner itself: the joiner sends its lobby keep-alives to its own address and the host removes it after `party_clientTimeout` (12 s; host check sub_823F3890, member last-heard at member + 96). Use 127.0.0.2 / 127.0.0.3 (tools/win/tests/zm_link_big.ps1). Two real PCs are not affected.

## More than 4 players (Zombies, experiment)

`--bo1zm_max_clients=8` (4 to 18, default 4 = the game unchanged) on every console in the lobby. At most 4 of them can share one console.

How it works:

- `com_maxclients` and `party_maxplayers` are registered 1..4; the setting raises both.
- The Multiplayer build is the same engine with 18 players. Matching every Zombies function with its Multiplayer twin shows the limits: an immediate that is 4 in one and 18 in the other. `tools/party_sites.txt` lists them; `tools/party_widen.py` (run by `zm/codegen.sh`) rewrites them in the generated code, and stops if an instruction is not what the list says.
- Tables with one entry per player are followed directly by other fields, so a 5th entry would overwrite those. They move to new guest memory (`zm/src/bo1zm_party_widen.cpp`, `kTables`): lobby members, session slots, client info (client and server), snapshot rings, message buffers, match statistics, score order.
- Tables that Multiplayer reaches through code with no match in Zombies do not show up in the comparison. Those were found from crashes and by reading the functions that loop to `com_maxclients`.

Known gaps:

- 2026-12-22, two copies on one PC, Kino der Toten: 4+1 and 4+4 players start and ran for over 2 minutes with zombies and god mode. Not tested: two PCs, dying and respawning, a second match in a row, more than 8 players.
- Player numbers in network messages were 2 bits wide (0-3), so player 5 arrived as player 1; now 5 bits as in Multiplayer (sites `BITS`). All consoles need the same `bo1zm_max_clients`.
- Maps have 4 start points and a starting score for 1-4 players. `PatchMorePlayers` (zm/src/bo1zm_script_patch.cpp) fills up
  the lists of start points in the shared script, before any map places its players (Shi No Numa and Verruckt do it with
  their own functions): each new point is a short step from one of the map's, as far as a player fits, with a floor below.
  Halfway between two points, the first version, was outside Shi No Numa and Verruckt. The score is the usual 500.
- Players 5 and up also need (zm/src/bo1zm_party_widen.cpp, both found on Moon, which crashed within seconds, but in code
  all maps use): their own timers for the model controllers (`sub_8211F640`; the 4-entry list lies right before the
  functions for player models), and no inverse kinematics (`sub_82388110`, `sub_82387A88`; they got the states of zombies).
  So their feet do not adapt to uneven ground.
- 2026-12-22: 4+4 players start on all ten round-based maps, all inside the map (about 30 s of play each, Moon 90 s; god mode,
  two copies on one PC, 20-44 fps per copy, slowest Call of the Dead). Dead Ops Arcade not tested.
- Open: with two copies on one PC, some textures get a flat green, teal or blue tint, mostly in the joining copy (Moon,
  Shangri-La, Verruckt, Five). On Moon it was mostly gone after a minute. Not seen with one copy on Moon. Cause unknown.
- Fixed: views 2-4 stuck on a blurred menu picture (`d3d12_split_after_upload`, on by default). The quads that put the
  views on the screen use the same shader as the lobby's blurred background. With a texture upload (compute) between
  two draws of one pipeline in a command list, the NVIDIA driver (621.47) ran the later draw with the descriptor index
  from the lobby, whatever the constant buffer had; probably a wrong shader specialization, seen only with two copies
  running. Binding everything again or marking the index non-uniform didn't help; a new command list does (about 4 more
  per frame at 4 views). Test: switch the setting live with `bo1ctl.py raw cvar d3d12_split_after_upload false`.
- 4+4 players also checked on Der Riese (start points, scores). `zm_link_big.ps1 -HostCmd 'ui_mapname <map>',
  'party_mapname <map>'` hosts another map.
- Fixed: black weapons and characters. The CPU wrote the game's model lighting texture (512x256x4, 2 MB) between its
  upload and the registration of its watch, so the old contents stayed. Such a texture now stays marked for reloading
  (`TextureCache::Texture::MakeUpToDateAndWatch`, log line `[tex-late-write]`).
- Left at 4: team grouping (823ED090, 823E87D0, 823EDCD8; Zombies has no teams), the vote list (823F63D0), session leave lists (82462C10, 82462F10, 82462DD0), statistics (8245D6B8, 8246F418).
- 2026-12-21: two copies crashed once in the lobby (null read, frame 0x8260E410, lr 0x824EA94C). Not seen again, cause unknown.
