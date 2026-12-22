// bo1-360-nx: a callback at the start of every guest VdSwap (the guest's end of frame), for title-side frame limiters
// that have no per-frame function of their own to hook.
#pragma once

namespace rex::system {
using GuestSwapHook = void (*)();
void SetGuestSwapHook(GuestSwapHook hook);
}  // namespace rex::system
