// Frame pacing: a precise 60 fps limiter in place of the game's own vsync.
//
// On the 360, r_vsync waits for the 60 Hz display. Under emulation that wait is not tied to a real display, so frames
// come out uneven (short and long frames alternating) even when the average is 60 fps. With bo1zm_frame_pacing =
// port (default) the game's r_vsync is kept at 0 and every Com_Frame starts exactly 1/60 s after the previous one: a
// high-resolution waitable timer sleeps most of the gap and a pause loop spins the last ~0.8 ms.
//
// Limiter: common/bo1_frame_limiter.h (approach from LucioXerus/bo1-recomp, MIT). "console" keeps the game's own r_vsync.

#include <cmath>

#include "bo1_frame_limiter.h"

#include <rex/cvar.h>
#include <rex/logging.h>

#include "bo1zm_console.h"

REXCVAR_DEFINE_STRING(bo1zm_frame_pacing, "port", "BO1 graphics",
                      "port: precise 60 fps limiter, every frame 16.7 ms (r_vsync off). console: the game's own "
                      "r_vsync, uneven under emulation")
    .allowed({"port", "console"});
REXCVAR_DEFINE_DOUBLE(bo1zm_target_fps, 60.0, "BO1 graphics", "Frame rate of the port limiter (30-240)")
    .range(30.0, 240.0);

namespace bo1zm {
void FramePacingTick() {
  const bool port = REXCVAR_GET(bo1zm_frame_pacing) == "port";
  // Keep r_vsync where the mode wants it (checked twice a second: map loads and the game's own menus can set it).
  static uint32_t frame = 0;
  if (++frame % 30 == 0) {
    double vsync = 0;
    const double want = port ? 0 : 1;
    if (DvarNumber("r_vsync", &vsync) && std::fabs(vsync - want) > 0.5) {
      static bool logged = false;
      if (!logged) {
        logged = true;
        REXLOG_INFO("bo1zm: frame pacing {}, r_vsync {}", REXCVAR_GET(bo1zm_frame_pacing), int(want));
      }
      QueueCommand(port ? "set r_vsync 0" : "set r_vsync 1");
    }
  }
  if (!port) return;
  static bo1::FrameLimiter limiter;
  limiter.Wait(REXCVAR_GET(bo1zm_target_fps));
}
}  // namespace bo1zm
