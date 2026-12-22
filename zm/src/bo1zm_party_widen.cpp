// More than 4 System Link lobby members (bo1zm_max_clients above 4, experiment).
//
// The two lobby ("party") objects, 0x83646EA0 and 0x83649F38 in TU11 default.xex, keep their members in a fixed
// table of 4 x 232 bytes at +4736, with other fields right after it. tools/party_widen.py (run by codegen.sh) routes
// every guest access that can reach that table through BO1_PW(), which looks up bo1zm_party_window: with more than 4
// slots the tables live in guest memory allocated here, sized for bo1zm_max_clients members. Whole-struct clears and
// copies (the native CRT memset / memcpy) are mirrored into the new tables by the observer below.
// The limits themselves (loops to 4, message widths, stack arrays) are in tools/party_sites.txt: every place where
// Zombies has 4 and the Multiplayer build of the same engine has 18. All consoles in a lobby need the same value.
// Found 2026-12-21: a 5th joiner got slot 4, past the table, and was removed at once.

#include <cstring>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/kernel/crt_observer.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

REXCVAR_DECLARE(int32_t, bo1zm_max_clients);  // bo1zm_console.cpp

// Read by the generated code (tools/party_widen.py): old table 0, old table 1, new table 0, new table 1, size.
extern "C" uint32_t bo1zm_party_window[5] = {0, 0, 0, 0, 0};
extern "C" int32_t bo1zm_party_slot_count = 4;
extern "C" int32_t bo1zm_party_session_shift = 0;
extern "C" int32_t bo1zm_party_sort_disp = -11128;  // 0x8364D488, relative to 0x83650000
extern "C" int32_t bo1zm_party_shift[24] = {};      // new - old address of the tables below

namespace {
uint32_t Load32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return __builtin_bswap32(v); }
void Store32(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(p, &v, 4); }

// Member i (4 and up) of a lobby object, or nullptr when the table was not moved.
uint8_t* ExtraMember(uint8_t* base, uint32_t party, int i) {
  for (int t = 0; t < 2; ++t) {
    if (bo1zm_party_window[4] && party + 4736 == bo1zm_party_window[t]) return base + bo1zm_party_window[2 + t] + 232 * i;
  }
  return nullptr;
}
template <typename F>
void ForExtraMembers(uint8_t* base, uint32_t party, int min_status, F&& f) {
  for (int i = 4; i < bo1zm_party_slot_count; ++i) {
    uint8_t* m = ExtraMember(base, party, i);
    if (m && m[0] >= min_status) f(i, m);
  }
}
}  // namespace

// Unrolled loops over the game's 4 members go on here with the others; off is the field's offset for member 0.
// mode 0: count, 1: or, 2: and, 3: bit mask of the members.
extern "C" uint32_t bo1zm_party_fold(uint8_t* base, uint32_t party, uint32_t off, int min_status, int mode, uint32_t acc) {
  ForExtraMembers(base, party, min_status, [&](int i, uint8_t* m) {
    if (mode == 0) ++acc;
    else if (mode == 3) acc |= 1u << i;
    else if (mode == 1) acc |= Load32(m + off - 4736);
    else acc &= Load32(m + off - 4736);
  });
  return acc;
}
extern "C" void bo1zm_party_clear(uint8_t* base, uint32_t party, uint32_t off, int min_status, uint32_t mask) {
  ForExtraMembers(base, party, min_status, [&](int, uint8_t* m) { Store32(m + off - 4736, Load32(m + off - 4736) & ~mask); });
}

// Whole functions that are one unrolled loop.
#define COUNT_HOOK(addr, test)                                                      \
  REX_EXTERN(__imp__sub_##addr);                                                    \
  REX_HOOK_RAW(sub_##addr) {                                                        \
    const uint32_t party = ctx.r3.u32, want = ctx.r4.u32;                           \
    (void)want;                                                                     \
    __imp__sub_##addr(ctx, base);                                                   \
    ForExtraMembers(base, party, 3, [&](int, uint8_t* m) { if (test) ++ctx.r3.u64; }); \
  }
COUNT_HOOK(823E25D0, Load32(m + 188) == want)
COUNT_HOOK(823E2650, m[192] != 0)
COUNT_HOOK(823F56E8, Load32(m + 176) == want)

REX_EXTERN(__imp__sub_823ED6B0);
REX_HOOK_RAW(sub_823ED6B0) {  // forget member r4 in everyone's mask
  const uint32_t party = ctx.r3.u32, member = ctx.r4.u32;
  __imp__sub_823ED6B0(ctx, base);
  bo1zm_party_clear(base, party, 4884, 2, member < 32 ? 1u << member : 0);
}

REX_EXTERN(__imp__sub_824619C0);
REX_HOOK_RAW(sub_824619C0) {  // free session slots
  const uint8_t* slots = base + ctx.r3.u32 + 104 + bo1zm_party_session_shift;
  __imp__sub_824619C0(ctx, base);
  for (int i = 4; i < bo1zm_party_slot_count; ++i) if (slots[16 * i]) --ctx.r3.s64;
}

namespace {
constexpr uint32_t kParties[2] = {0x83646EA0u, 0x83649F38u};
constexpr uint32_t kTableOffset = 4736, kMemberSize = 232, kGameSlots = 4;
uint8_t* g_base = nullptr;

// Other tables with one entry per player and room for 4 (numbers = T<n> in tools/party_sites.txt). Most follow each
// other inside a bigger struct, so a 5th entry would overwrite the next field. Table 0 is not static, see below.
struct Table { uint32_t address, stride; };
constexpr uint32_t kSvs = 0x83585780, kSnapInfo = 0x83602700, kMatchInfo = 0x82BBD470;
constexpr Table kTables[24] = {
    {0, 1536},                  // 0: client info in the client's game state
    {0x82DAA268 + 80, 1536},    // 1: client info, server
    {kSvs + 24628, 4}, {kSvs + 24644, 4}, {kSvs + 24660, 4},  // 2-4: next snapshot entity / actor / client
    {kSvs + 24680, 4}, {kSvs + 24696, 4}, {kSvs + 24712, 4},  // 5-7: their ring buffers
    {kSvs + 69820, 4},                                        // 8
    {kSnapInfo + 36, 4}, {kSnapInfo + 60, 4}, {kSnapInfo + 76, 4}, {kSnapInfo + 92, 4},  // 9-12: copies for the worker
    {0x835C2608, 52}, {0x835C2700, 65536},                    // 13, 14: snapshot messages and their buffers
    {0, 0},                                                   // 15: 13 relative to 14
    {kMatchInfo + 880, 4}, {kMatchInfo + 896, 4}, {kMatchInfo + 912, 4}, {kMatchInfo + 928, 40},  // 16-19: match statistics
    {0x82DC17CC, 4},            // 20: clients sorted by score
    {0x832DB014, 4},            // 21
    {0x827D9D78, 416},          // 22: player names on screen (4 local views x 104)
    {0x832D01F8, 68},           // 23: bandwidth history
};
// Client game state: one block per local player, allocated for each map, pointer at kCgPointer. The moved client info
// tables keep the same distance from each other, so one shift serves all of them.
constexpr uint32_t kCgPointer = 0x836DBAAC, kCgSize = 845136, kCgClientInfo = 767616, kClientInfoSize = 1536;
uint32_t g_client_info = 0;

// A clear that covers a whole old table empties the new one.
void ClearTables(const uint8_t* d, size_t n) {
  auto covers = [&](uint32_t address, uint32_t size) { return d <= g_base + address && d + n >= g_base + address + size; };
  for (int i = 1; i < 24; ++i) {
    const Table& t = kTables[i];
    if (t.address && covers(t.address, 4 * t.stride)) std::memset(g_base + uint32_t(t.address + bo1zm_party_shift[i]), 0, size_t(t.stride) * bo1zm_party_slot_count);
  }
  const uint32_t cg = Load32(g_base + kCgPointer);
  if (!cg) return;
  bo1zm_party_shift[0] = int32_t(g_client_info - (cg + kCgClientInfo));  // the game clears the block right after allocating it
  for (uint32_t i = 0; i < 4; ++i) {
    if (covers(cg + i * kCgSize + kCgClientInfo, 4 * kClientInfoSize))
      std::memset(g_base + g_client_info + i * kCgSize, 0, size_t(kClientInfoSize) * bo1zm_party_slot_count);
  }
}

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
  if (op == rex::kernel::crt::MemOp::kSet && g_client_info && d >= g_base && d < g_base + 0x100000000ull) ClearTables(d, n);
  for (int t = 0; t < 2; ++t) {
    uint8_t* moved = g_base + bo1zm_party_window[2 + t];
    uint32_t lo, hi;
    // Copy out of a party (snapshot): the game's old table is stale, give the copy the moved members.
    if (op == rex::kernel::crt::MemOp::kCopy && Overlap(s, n, t, lo, hi)) {
      std::memcpy(d + (g_base + bo1zm_party_window[t] + lo - s), moved + lo, hi - lo);
    }
    // Members past the game's 4: a whole clear empties them, a copy between the two lobby objects takes them along.
    if (Overlap(d, n, t, lo, hi) && lo == 0 && hi == kGameSlots * kMemberSize) {
      const uint8_t* from = nullptr;
      if (op == rex::kernel::crt::MemOp::kCopy && Overlap(s, n, 1 - t, lo, hi) && lo == 0 && hi == kGameSlots * kMemberSize)
        from = g_base + bo1zm_party_window[2 + 1 - t];
      const size_t extra = bo1zm_party_window[4] - kGameSlots * kMemberSize;
      if (from) std::memcpy(moved + hi, from + hi, extra);
      else std::memset(moved + kGameSlots * kMemberSize, 0, extra);
    }
    // Clear of / copy into a party: the old table now holds the new bytes, carry them over.
    if (Overlap(d, n, t, lo, hi)) std::memcpy(moved + lo, g_base + bo1zm_party_window[t] + lo, hi - lo);
  }
}
}  // namespace

namespace bo1zm {
void SetupPartyWiden() {
  const uint32_t slots = uint32_t(REXCVAR_GET(bo1zm_max_clients));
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
  // Lobby order array (int[4] at 0x8364D488).
  const uint32_t order = memory->SystemHeapAlloc(slots * 4);
  if (!order) return;
  for (uint32_t i = 0; i < slots; ++i) Store32(g_base + order + 4 * i, i);
  bo1zm_party_sort_disp = int32_t(order - 0x83650000u);
  // Session slots: 4 x 16 bytes at +104, followed by 30 x 64 bytes of addresses of which at most 18 are used. The
  // slots move into the unused end of those (from entry 19.5), so they travel with the object when it is copied.
  // Per-player tables: one block, each table on its own cache lines.
  uint32_t total = 0, offset[24] = {};
  for (int i = 1; i < 24; ++i) { offset[i] = total; total += (kTables[i].stride * slots + 127) & ~127u; }
  const uint32_t block = memory->SystemHeapAlloc(total, 128);
  const uint32_t client_info = memory->SystemHeapAlloc(3 * kCgSize + slots * kClientInfoSize, 128);
  if (!block || !client_info) {
    REXLOG_ERROR("bo1zm: player tables not moved (no guest memory)");
    return;
  }
  std::memset(g_base + block, 0, total);
  std::memset(g_base + client_info, 0, 3 * kCgSize + slots * kClientInfoSize);
  for (int i = 1; i < 24; ++i) if (kTables[i].address) bo1zm_party_shift[i] = int32_t(block + offset[i] - kTables[i].address);
  bo1zm_party_shift[15] = bo1zm_party_shift[13] - bo1zm_party_shift[14];
  g_client_info = client_info;
  bo1zm_party_session_shift = 1312;
  bo1zm_party_slot_count = int32_t(slots);
  rex::kernel::crt::SetMemOpObserver(OnMemOp);  bo1zm_party_window[4] = size;  // last: turns the redirect on
  REXLOG_WARN("bo1zm: lobby member table moved to {:08X} / {:08X}, {} slots (experiment, bo1zm_max_clients)",
              bo1zm_party_window[2], bo1zm_party_window[3], slots);
}
}  // namespace bo1zm
