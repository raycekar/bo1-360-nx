// Precise frame limiter shared by bo1zm and bo1mp: a high-resolution waitable timer sleeps most of the gap to the next
// frame and a pause loop spins the last ~0.8 ms. Approach from LucioXerus/bo1-recomp (MIT), src/bo1_framerate.cpp.
#pragma once

#include <cstdint>

#include <immintrin.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace bo1 {

class FrameLimiter {
 public:
  FrameLimiter() {
    QueryPerformanceFrequency(&freq_);
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer_) timer_ = CreateWaitableTimerW(nullptr, TRUE, nullptr);  // pre-1803 Windows: 1 ms resolution
  }
  ~FrameLimiter() {
    if (timer_) CloseHandle(timer_);
  }
  FrameLimiter(const FrameLimiter&) = delete;
  FrameLimiter& operator=(const FrameLimiter&) = delete;

  void Wait(double fps) {
    const int64_t period = int64_t(double(freq_.QuadPart) / fps);
    const int64_t now = Now();
    // First frame, or far behind (a load or a hitch): restart the cadence rather than rushing frames to catch up.
    if (next_ == 0 || now - next_ > period * 2) {
      next_ = now + period;
      return;
    }
    const int64_t spin = int64_t(double(freq_.QuadPart) * kSpinSeconds);
    if (timer_ && next_ - now > spin) {
      LARGE_INTEGER due;
      due.QuadPart = -((next_ - spin - now) * 10000000 / freq_.QuadPart);  // relative, 100 ns units
      if (due.QuadPart < 0 && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE))
        WaitForSingleObject(timer_, INFINITE);
    }
    while (Now() < next_) _mm_pause();
    next_ += period;
  }

 private:
  static constexpr double kSpinSeconds = 0.0008;  // high-resolution timer sleeps are good to ~0.5 ms
  int64_t Now() const {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart;
  }
  LARGE_INTEGER freq_{};
  HANDLE timer_ = nullptr;
  int64_t next_ = 0;
};

}  // namespace bo1
