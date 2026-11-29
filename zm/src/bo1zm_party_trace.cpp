// Diagnostic (log_party): which System Link lobby ("party") functions run, how often, and from where. Written to find
// why a host drops joiners after party_clientTimeout (12 s): the party update (sub_823E9A98) tears the party down
// when its last-heard time (+6724) gets too old, and these are the functions that refresh it, plus the ping sender
// and the teardown.

#include <array>
#include <atomic>
#include <chrono>
#include <mutex>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(log_party, false, "Log", "Log System Link lobby (party) function calls, every 5 s");

namespace {
struct Counter {
  const char* name;
  std::atomic<uint32_t> calls{0};
  std::atomic<uint32_t> last_lr{0};
};
Counter g_counters[] = {
    {"823EC550 refresh"}, {"823E8E10 refresh"}, {"823EB890 refresh"}, {"823E5928 refresh"},
    {"823EBB68 refresh"}, {"823E9290 refresh"}, {"823EC1F8 refresh"}, {"823E8F70 refresh"},
    {"823E8C38 ping"},    {"823E6DE0 teardown"}, {"823FEF78 member"}, {"823F2278 member"},
    {"823EF6C0 member"},  {"823F2D40 member"},   {"823F07A0 member"},  {"823F0AE8 remove"},
};

void Note(int i, uint32_t lr) {
  if (!REXCVAR_GET(log_party)) return;
  g_counters[i].calls.fetch_add(1, std::memory_order_relaxed);
  g_counters[i].last_lr.store(lr, std::memory_order_relaxed);
  static std::mutex m;
  static auto window = std::chrono::steady_clock::now();
  std::lock_guard lock(m);
  const auto now = std::chrono::steady_clock::now();
  if (now - window < std::chrono::seconds(5)) return;
  window = now;
  for (auto& c : g_counters) {
    const uint32_t n = c.calls.exchange(0);
    if (n) REXLOG_INFO("[party] 5 s: {} x{} (last from {:08X})", c.name, n, c.last_lr.load());
  }
}
}  // namespace

#define PARTY_HOOK(addr, index)                 \
  REX_EXTERN(__imp__sub_##addr);                \
  REX_HOOK_RAW(sub_##addr) {                    \
    Note(index, uint32_t(ctx.lr));              \
    __imp__sub_##addr(ctx, base);               \
  }

PARTY_HOOK(823EC550, 0)
PARTY_HOOK(823E8E10, 1)
PARTY_HOOK(823EB890, 2)
PARTY_HOOK(823E5928, 3)
PARTY_HOOK(823EBB68, 4)
PARTY_HOOK(823E9290, 5)
PARTY_HOOK(823EC1F8, 6)
PARTY_HOOK(823E8F70, 7)
PARTY_HOOK(823E8C38, 8)
PARTY_HOOK(823E6DE0, 9)
PARTY_HOOK(823FEF78, 10)
PARTY_HOOK(823F2278, 11)
PARTY_HOOK(823EF6C0, 12)
PARTY_HOOK(823F2D40, 13)
PARTY_HOOK(823F07A0, 14)
PARTY_HOOK(823F0AE8, 15)

REX_EXTERN(__imp__sub_823F3890);
REX_HOOK_RAW(sub_823F3890) {  // party host frame: log the party object once
  static std::atomic<uint32_t> seen{0};
  if (REXCVAR_GET(log_party) && seen.exchange(ctx.r3.u32) != ctx.r3.u32) REXLOG_INFO("[party] host party object {:08X}", ctx.r3.u32);
  __imp__sub_823F3890(ctx, base);
}
