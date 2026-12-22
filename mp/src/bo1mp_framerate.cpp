// Multiplayer frame pacing: the same precise 60 fps limiter as Zombies (common/bo1_frame_limiter.h) in place of the
// game's own r_vsync, which comes out uneven under emulation.
//
// Zombies runs its limiter in a hook on Com_Frame and turns r_vsync off through the game's console. Multiplayer has
// neither hooked yet, so the limiter runs at the start of every guest VdSwap (the SDK's guest swap hook), and r_vsync
// is kept at 0 through its dvar_t (+16 type, bool 0; +24 current value).

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "bo1_frame_limiter.h"

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/guest_swap_hook.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_STRING(bo1mp_frame_pacing, "port", "BO1 graphics",
                      "port: precise 60 fps limiter, every frame 16.7 ms (r_vsync off). console: the game's own "
                      "r_vsync, uneven under emulation")
    .allowed({"port", "console"});
REXCVAR_DEFINE_DOUBLE(bo1mp_target_fps, 60.0, "BO1 graphics", "Frame rate of the port limiter (30-240)")
    .range(30.0, 240.0);

namespace {

uint32_t be32(const uint8_t* p) { return __builtin_bswap32(*reinterpret_cast<const uint32_t*>(p)); }

// TU11 default_mp.xex: r_vsync is registered by Dvar_RegisterBool (sub_823E3E80) in the renderer's dvar setup and
// its dvar_t* is kept in this global (the stw right after the call).
constexpr uint32_t kVsyncDvarPtr = 0x8449D48C;

void OnGuestSwap() {
  const bool port = REXCVAR_GET(bo1mp_frame_pacing) == "port";
  static uint32_t frame = 0;
  static uint32_t vsync_dvar = 0;
  ++frame;
  uint8_t* base = rex::system::kernel_state()->memory()->virtual_membase();
  // The dvar exists once the renderer has registered it.
  if (!vsync_dvar && frame % 60 == 0) {
    const uint32_t d = be32(base + kVsyncDvarPtr);
    if (d >= 0x40000000u && d < 0xC0000000u && be32(base + d + 16) == 0) {
      vsync_dvar = d;
      REXLOG_INFO("bo1mp: r_vsync at {:08X} (was {}); frame pacing {}", d, base[d + 24],
                  REXCVAR_GET(bo1mp_frame_pacing));
    }
  }
  if (vsync_dvar && frame % 30 == 0) {
    const uint8_t want = port ? 0 : 1;
    if (base[vsync_dvar + 24] != want) base[vsync_dvar + 24] = want;
  }
  if (!port) return;
  static bo1::FrameLimiter limiter;
  limiter.Wait(REXCVAR_GET(bo1mp_target_fps));
}

struct Install {
  Install() { rex::system::SetGuestSwapHook(&OnGuestSwap); }
} g_install;

}  // namespace
