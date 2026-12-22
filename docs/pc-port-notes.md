# PC port notes (2026-11-27)

What runs, the settings the port adds, and what was learned on the way. Hardware for the numbers: Ryzen 7 5800H,
RTX 3060 Laptop, Windows 11, 1280x720 windowed.

## What runs

| | Result |
|---|---|
| Zombies solo, every map | ~57-60 fps with zombies (Kino, Five, Nacht, Verrückt, Shi No Numa, Der Riese, Ascension, Call of the Dead, Shangri-La, Moon) |
| Zombies 3 players (Kino) | ~50 fps |
| Zombies 4 players (Kino) | ~49-55 fps (replay thread; ~43-45 before) |
| Multiplayer solo (Array) | 58-60 fps |
| Multiplayer 4 players | ~25 fps |
| System Link, two copies on one PC | Zombies host + joiner in the same match |
| Not tested | internet play with a join code; two PCs |

## Settings the port adds (`bo1zm.toml` / `--name=value`)

| Setting | Default | What it does |
|---|---|---|
| `bo1zm_local_players` | 4 | Split-screen players in Zombies (2-4) |
| `bo1zm_pmem_extra_mb` | 48 | Extra MB for the game's 427 MB physical-memory pool (4 players on Kino ran 576 KB short) |
| `bo1zm_graphics_preset` | 360 | lowest / low / 360 / high / ultra (below) |
| `bo1zm_god` | false | God mode (dvar checked by the damage script, switchable in a match) |
| `bo1zm_splitscreen_fog` | true | false = full view distance in split screen |
| `show_shader_progress` | true | "BUILDING SHADERS" at the top while pipelines are built |
| `readback_memexport` | false (app default) | CPU readback of shader memexport; on cost a GPU sync per draw |
| `texture_cache_memory_limit_*` | 128 / 1024 / 2048 MB | Render-to-texture / soft / hard (app defaults) |
| `d3d12_adapter` | -1 | -1 now prefers the high-performance GPU (hybrid laptops ran on the iGPU before) |
| `net_lan_address`, `net_system_link_peers` | "" | Two copies on one PC: 127.0.0.3 / 127.0.0.2, each other as peers (never 127.0.0.1: it means "this console", and the host drops the joiner after 12 s) |
| `bo1_online` | "" | "host" or a join code "XXXX-XXXX": System Link over the internet (docs/online-plan.md; not yet tested between two PCs) |
| `kernel_poll_yield` | false | SwitchToThread after an empty zero-timeout wait (BO1 polls ~200,000 times/s) |
| `d3d12_pipeline_wait_budget_ms` | 8 | Per frame, how long draws may wait for a pipeline still being built before being skipped (skipped draws = flickering models; cold cache on Kino: hundreds of skips per 10 s -> mostly 0) |
| `d3d12_replay_thread` | true | Fill and submit D3D12 command lists on a second thread |
| `shared_memory_invalidation_pages` | 64 | Pages marked stale around a CPU write to GPU-used memory (keep 64 for BO1) |
| `bo1zm_frame_pacing` | port | port = precise 60 fps limiter at the start of Com_Frame, game `r_vsync` kept at 0; console = the game's own `r_vsync` (uneven under emulation) |
| `bo1zm_target_fps` | 60 | Limiter rate (30-240) |
| `bo1mp_frame_pacing`, `bo1mp_target_fps` | port, 60 | Multiplayer: the same limiter, run at every guest VdSwap (SDK `SetGuestSwapHook`); r_vsync kept at 0 through its dvar_t (pointer in the global 0x8449D48C, TU11) |
| `texture_reload_late_writes` | true | Reload textures the CPU wrote during their upload; false = weapons and characters can stay black in split screen (no speed difference: 4P Multiplayer ~45 fps either way) |
| `d3d12_split_after_upload` | true | New command list when a texture upload falls between two draws with the same shader; false = split-screen views 2-4 can stay on an old menu picture on NVIDIA (no measurable cost, 4P Kino 60 fps) |
| `d3d12_texture_recycle_mb` | 512 | Released texture resources kept for new textures of the same size and format (BO1 streams textures through a fixed pool; 4P Multiplayer created ~500 textures/s). 0 = release at once |
| `d3d12_vertex_upload_index_window` | true | Upload only the vertex range a draw's indices use from large vertex buffers (4P Kino 55 -> 60 fps); false if models ever look wrong |
| `shared_memory_stream_hot_vertices` | true | Vertex buffers up to 256 KB in pages the CPU rewrites every frame are copied per draw instead of re-protected (`[stream]` log line) |

Vertex upload, from LucioXerus/rexglue-sdk 6489f23 (2026-12-18):
- Fix: IssueSwap now resets the whole vertex-buffer residency (address/size too), as Xenia does. Before, a buffer at
  the same address and size as last frame counted as resident, so vertices the CPU rewrote there were not uploaded.
- Hot-vertex streaming. 4P Kino, 3 x 10 s, two runs each: on 43-46 / 48-49 fps, off 46-47 / 47 fps, so within noise.
  It moves only ~35 MB/s; the normal path still re-uploads ~1.8 GB/s in ~31,600 uploads/s, mostly the game's dynamic
  vertex buffer (bound whole, over 256 KB). That is the remaining 4P cost.

4-player GPU thread, 2026-12-18 (`log_host_profile`, now with real CPU time per thread from GetThreadTimes; the GPU
command processor is guest thread t3 in the profile, ~90 % busy, the limit; the five job workers spin at ~95 %):
- Type-0 packets of consecutive registers go through `WriteRegisterRangeFromRing` (shader constants copied at once)
  instead of one `WriteRegister` per register; `RequestRanges` reuses its vector and skips the global lock when all
  pages are valid. 43 -> 51 fps.
- `d3d12_vertex_upload_index_window` (default true): BO1 binds its >4 MB dynamic vertex buffer whole for every draw
  and leaves VGT_MIN/MAX_VTX_INDX at 0 / 0xFFFFFF, so each draw uploaded every page the CPU had touched anywhere in
  it (~19 GB per 10 s, one MB at 0x0D0xxxxx alone ~10 GB). Now buffers over 64 KB are requested only between the
  draw's lowest and highest vertex index, scanned from the guest index buffer (when every fetch of the buffer is
  indexed by r0.x). Uploads 19-22 -> ~6.5 GB per 10 s. 4P Kino with players alive (bo1zm_god): 55-56 -> 59-60 fps
  (the 60 fps limiter); models checked in a screenshot of all four views.
- Diagnostics: `[upload]` top MB regions, `[upload-req]` uploads by request size, `[vertex-window]`,
  `[memexport-full]` (draws that request all of shared memory; none in Kino).

4-player by map, 2026-12-21 (`tools/win/tests/measure_4p_maps.ps1`, god mode, about a minute in, three 10 s windows):
Kino 59-60, Nacht 60, Verruckt 59-60, Der Riese 59-60, Moon 58-60, Shangri-La 58-60, Five 55-58, Shi No Numa 52-53,
Ascension 38-42, Call of the Dead 31-34 fps. No crashes; all four views drawn on every map. On Call of the Dead t3 is
still ~90 % busy with no single hot spot (UpdateBindings 6 %, NtProtectVirtualMemory 5 %, IssueDraw 4 %, texture
lookups, render-target transfers): it is the same per-draw cost as Kino with about twice the work per frame.

Multiplayer 4-player, 2026-12-21 (`tools/win/tests/measure_mp.ps1 -Pads 4`, Array TDM): ~25 fps before; 27-33 with
the Zombies GPU changes; **43-46** with `d3d12_texture_recycle_mb`. The GPU thread spent ~14 % in driver allocation
calls (NtGdiDdDDICreateAllocation / DestroyAllocation2): 2,000-6,000 textures created per 10 s, ordinary DXT map
textures at new addresses as the game's image streaming refilled its pool for four views; raising the texture cache
limits did not change it. With the recycle pool ~86 % of new textures reuse a resource. Remaining: GPU thread ~80 %,
GPU ~65 %, main thread mostly spinning on its job queue. Zombies with the pool: Kino 4P 58-59 (unchanged, Kino never
evicts), Call of the Dead 31-34 -> 35-36, Ascension unchanged. Solo Multiplayer with the limiter: 60.0 fps, spread
0.00 ms (0.8 ms with the game's vsync).

Frame pacing (approach from LucioXerus/bo1-recomp, MIT). The `[frames]` log line (`log_frame_stats`) now also gives
the spread (standard deviation) of frame times and the frames more than 2 ms off 16.7 ms. Kino solo, 60 s each,
2026-12-18: console 0.80-1.41 ms spread, up to 54 uneven frames per 10 s; port 0.46-0.59 ms (one window 0.88), 2-4
uneven (one 23).

Graphics presets (the game's own dvars; the engine caps dynamic and shadow-casting lights at 4 and the LOD scale at
1, so "above the 360" means detail and sharpness, not more lights):

| Preset | Shadows | Dynamic lights | Models | DOF |
|---|---|---|---|---|
| lowest | off (`sm_enable 0`) | 0 | LOD scale 2 | off |
| low | 1 light | 2 | LOD scale 1.5 | off |
| 360 | untouched | | | |
| high | full-res spot shadows | radius 300 | LOD bias -200 | |
| ultra | full-res spot shadows | radius 400 | LOD bias -500 | |

Lower presets do not raise 4-player fps on this PC (~44 with all): the GPU command thread is the limit, not shadows.

## Speed: what mattered

1. Hybrid laptops: DXGI listed the iGPU first; `d3d12_adapter = -1` now asks for the high-performance GPU.
2. BO1's job system polls an event with a zero timeout ~200,000 times a second; each poll also did SwitchToThread.
   Not yielding (`kernel_poll_yield = false`) took solo Kino to 60. (A lock-free "poll hint" that skipped the host
   wait broke rendering: some signal path bypasses XEvent::Set; `kernel_fast_event_poll` stays off.)
3. Memexport readback fell back to a full GPU sync per draw (~800/s with zombies): off for BO1.
4. 1 ms timer resolution and no power throttling for the process.

Tried without gain: back-off in the job workers, eliding the reservation write-back of lwarx/stwcx (tools/reservation_writeback.py),
D3D12 submit-on-primary-buffer-end off, lower graphics presets for 4 players.

### 4 players

At 4 views the GPU command processor thread (t3) is ~95 % busy; the GPU itself 50-65 %. The guest main thread and
job workers only look busy: blocked jobs are re-queued ~2.7 million times a second while they wait for it. t3's time:
NVIDIA driver ~23 %, WriteRegister ~10 %, UpdateBindings ~5 %, NtProtectVirtualMemory ~4 % (~3,600 write-watch faults
a second), per-draw heap allocations ~3 %, shader lookups ~3 %, texture lookups ~4 %. 60 fps needs ~1/3 less t3 time.

**Replay thread (done, `d3d12_replay_thread`, on by default).** Replaying the recorded commands into the D3D12
command list and submitting took ~15 % of t3 at 4 views. EndSubmission now hands the recorded stream and its allocator
to a "D3D12 Replay" thread, which fills `command_list_`, executes it and signals `submission_fence_` in order. The swap
(before the presenter's own commands), UpdateTileMappings (shared memory, scaled resolve) and out-of-submission queue
signals call `FlushReplay()` first. Same 4-player god-mode scene on Kino: ~50 -> ~55 fps; the replay thread is ~20 % busy.

**What t3 does now** (`log_host_profile_callers=2` names two callers per sample): ~12 % copying CPU-written guest
memory into upload buffers (`D3D12SharedMemory::UploadRanges`; `[upload]` log: ~1.9 GB/s at 4 views, ~33,000 uploads
a second), ~6 % re-protecting those pages (`VirtualProtect`), ~8 % register writes, ~4 % UpdateBindings.

Tried without gain or with glitches:
- Narrower invalidation per write fault (`shared_memory_invalidation_pages`, default 64 = 256 KB): 16/4/1 pages
  give 1.5-3.5x the faults for 20-45 % less upload; 4P fps drops (48 -> 39 -> 30). Kept at 64.
- Doing the upload memcpy at replay time (on the replay thread): +3 fps but spiky, stretched geometry. The game reuses
  dynamic vertex memory as soon as the command processor has passed the draw (fences are written back at record
  time), so the copy has to happen while recording.

## Other fixes

- 4-player "Out of memory": BO1's PMem pool (`bo1zm_memory.cpp`).
- XamLoaderLaunchTitle (the 360 relaunches the title to start a split-screen match and after a fatal error) keeps the
  command line and hands over the launch data (`launch_data_file`).
- System Link on one PC (`net_lan_address`, `net_system_link_peers`).
- "64.0.-1" in the menu corner is the offline `ffotdversion` (the Live patch version): authentic, left as is.

## Diagnostics (all off by default unless noted)

| Setting / log | What it shows |
|---|---|
| `[frames]`, `[hitch]` (on) | fps every 10 s; frames of 100 ms or more |
| `log_host_profile` (+ `_lines`, `_thread`, `_callers`) | hottest host functions per thread (PDBs; modules without a PDB by name), busy share per thread, `[hitch-prof]` per slow frame; `_callers=N` adds N callers for the `_thread` thread |
| `log_new_pipelines` | each pipeline created during play (what triggers "Building shaders") |
| `[upload]`, `[replay]` (on) | guest memory re-uploaded to the GPU per 10 s; replay thread busy time |
| `log_wait_profile` | where guest threads block, with caller and caller's caller |
| `log_job_counts` | job queue push / pop / take-job counts, sampled push callers |
| `[gpu-alloc]` (on) | D3D12 resource creations per call site |
| `[gpu-wait]` (on) | CPU waits on the GPU of 10 ms or more, with the caller offset |
| `[watch]` (on) | write-watch access-violation faults per 10 s |
| `[waitout]`, `[sleep]` (on) | guest waits that time out after >= 50 ms; guest sleeps >= 50 ms |
| `[Com_Error]`, `[Sys_Error]`, `[OutOfMemory]` (on) | engine errors with callers (the 360 relaunch hides them otherwise) |
| `net_system_link_trace`, `net_system_link_dump` | System Link packets (the dump with their first bytes) |

## In-game settings

Zombies: main menu > Options > PC PORT SETTINGS (graphics preset, kept in `bo1zm_menu.txt`), and in a match pause >
Options > PC PORT SETTINGS (graphics plus god mode, infinite ammo, FOV, move speed, jump height, unlimited sprint, third
person; cheats are per game, for all players, off at the start of each match). How: [menus-research.md](menus-research.md).
