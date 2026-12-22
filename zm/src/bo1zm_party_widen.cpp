// More than 4 System Link lobby members (bo1zm_party_slots, experiment).
//
// The two lobby ("party") objects, 0x83646EA0 and 0x83649F38 in TU11 default.xex, keep their members in a fixed
// table of 4 x 232 bytes at +4736, with other fields right after it. tools/party_widen.py (run by codegen.sh) routes
// every guest access that can reach that table through BO1_PW(), which looks up bo1zm_party_window: with more than 4
// slots the tables live in guest memory allocated here, sized for bo1zm_party_slots members. Whole-struct clears and
// copies (the native CRT memset / memcpy) are mirrored into the new tables by the observer below.
// Found 2026-12-21: a 5th joiner got slot 4, past the table, and was removed at once.

#include <cstring>

#include <rex/cvar.h>
#include <rex/kernel/crt_observer.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

REXCVAR_DEFINE_INT32(bo1zm_party_slots, 4, "BO1",
                     "System Link lobby members (experiment): 4 is the game's own table; more moves it to a bigger one")
    .range(4, 18);

// Read by the generated code (tools/party_widen.py): old table 0, old table 1, new table 0, new table 1, size.
extern "C" uint32_t bo1zm_party_window[5] = {0, 0, 0, 0, 0};

namespace {
constexpr uint32_t kParties[2] = {0x83646EA0u, 0x83649F38u};
constexpr uint32_t kTableOffset = 4736, kMemberSize = 232, kGameSlots = 4;
uint8_t* g_base = nullptr;

// Host range [p, p + n) against old table t (the game's 4 slots): overlap as an offset range inside the table.
bool Overlap(const uint8_t* p, size_t n, int t, uint32_t& lo, uint32_t& hi) {
  const uint8_t* table = g_base + bo1zm_party_window[t];
  const uint8_t* end = table + kGameSlots * kMemberSize;
  const uint8_t* a = p < table ? table : p;
  const uint8_t* b = p + n > end ? end : p + n;
  if (a >= b) return false;
  lo = uint32_t(a - table);
  hi = uint32_t(b - table);
  return true;
}

void OnMemOp(rex::kernel::crt::MemOp op, void* dst, const void* src, size_t n) {
  auto* d = static_cast<uint8_t*>(dst);
  auto* s = static_cast<const uint8_t*>(src);
  for (int t = 0; t < 2; ++t) {
    uint8_t* moved = g_base + bo1zm_party_window[2 + t];
    uint32_t lo, hi;
    // Copy out of a party (snapshot): the game's old table is stale, give the copy the moved members.
    if (op == rex::kernel::crt::MemOp::kCopy && Overlap(s, n, t, lo, hi)) {
      std::memcpy(d + (g_base + bo1zm_party_window[t] + lo - s), moved + lo, hi - lo);
    }
    // Clear of / copy into a party: the old table now holds the new bytes, carry them over.
    if (Overlap(d, n, t, lo, hi)) std::memcpy(moved + lo, g_base + bo1zm_party_window[t] + lo, hi - lo);
  }
}
}  // namespace

namespace bo1zm {
void SetupPartyWiden() {
  const uint32_t slots = uint32_t(REXCVAR_GET(bo1zm_party_slots));
  if (slots <= kGameSlots) return;
  auto* memory = REX_KERNEL_MEMORY();
  g_base = memory->virtual_membase();
  const uint32_t size = slots * kMemberSize;
  for (int t = 0; t < 2; ++t) {
    const uint32_t moved = memory->SystemHeapAlloc(size);
    if (!moved) {
      REXLOG_ERROR("bo1zm: lobby table not moved (no guest memory)");
      return;
    }
    std::memset(g_base + moved, 0, size);
    std::memcpy(g_base + moved, g_base + kParties[t] + kTableOffset, kGameSlots * kMemberSize);
    bo1zm_party_window[t] = kParties[t] + kTableOffset;
    bo1zm_party_window[2 + t] = moved;
  }
  rex::kernel::crt::SetMemOpObserver(OnMemOp);
  bo1zm_party_window[4] = size;  // last: turns the redirect on
  REXLOG_WARN("bo1zm: lobby member table moved to {:08X} / {:08X}, {} slots (experiment, bo1zm_party_slots)",
              bo1zm_party_window[2], bo1zm_party_window[3], slots);
}
}  // namespace bo1zm
