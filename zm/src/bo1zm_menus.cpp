// The port's settings page inside BO1's own menus.
//
// BO1's menus are compiled assets (menuDef / itemDef, layouts in docs/menus-research.md) loaded into a fixed pool in
// the exe's data. Options > STEREOSCOPIC 3D SETTINGS opens "options_3d", a page with two choice rows (3D on/off,
// crosshair depth) that means nothing on a PC. That page is rewritten in place after each UI load:
//   - its title, caption and row labels become the port's (text constants in the items' text expressions),
//   - each choice row is bound to a port dvar with the port's choices (multiDef: labels, values, count),
//   - the hint line of each row (the onFocus script's `set ui_hint_text "..."`) gets the port's description,
// and the Options row is renamed. The rows drive dvars, read every half second here:
//   bo1zm_graphics  lowest / low / 360 / high / ultra  -> bo1zm_graphics_preset (bo1zm_options.cpp)
//   bo1zm_god       0 / 1                              -> god mode, live (the damage script checks the dvar)
// Choices are kept in bo1zm_menu.txt beside the exe and restored at the next start.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <windows.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/system/kernel_state.h>

#include "bo1zm_console.h"

REXCVAR_DECLARE(std::string, bo1zm_graphics_preset);
REXCVAR_DECLARE(bool, bo1zm_god);

namespace {

uint8_t* g_base = nullptr;

// Menu pool in the exe's data (TU11): menuDef_t slots of 424 bytes, one of them at 8288CF68.
constexpr uint32_t kMenuPoolAnchor = 0x8288CF68;
constexpr uint32_t kMenuSize = 0x1A8;
constexpr int kMenuSlotsAround = 600;

// menuDef_t (360): name +0, itemCount +188, items +416. itemDef_s: 280 bytes, name +0, type +176, dvar +188,
// typeData +204 (textDef*), onEvent +268. textDef_s: text +128, textExp +132, textTypeData +136 (focusItemDef*).
// focusItemDef_s (360): multiDef* at +4. multiDef_s: dvarList[32] +0, dvarStr[32] +128, dvarValue[32] +256,
// count +384, strDef +392. ExpressionStatement: numRpn +8, rpn +12; rpn entry 12 bytes {type, dataType, value}.
// GenericEventHandler {name, script, next}; GenericEventScript: action +28, next +40.
constexpr int kItemMulti = 10;

// Every guest access here may hit memory a zone just freed (map loads unload the front end's menus while a pass
// runs, and the readable-range cache below is only refreshed every 8 s): copies go through SEH, and a fault reads as
// 0 / is dropped instead of taking the game down (Nacht crashed this way, 2026-11-28).
// Through a volatile pointer: the copy stays a real call inside __try. (Clang catches only faults raised in calls
// made inside __try; inlined, the copy was merged with the caller's memchr and read the source outside the guard.)
void* (*volatile g_copy)(void*, const void*, size_t) = &std::memcpy;
__attribute__((noinline)) bool SafeCopy(void* dst, const void* src, size_t n) {
  __try {
    g_copy(dst, src, n);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}
uint32_t U32(uint32_t a) {
  uint32_t v = 0;
  return SafeCopy(&v, g_base + a, 4) ? __builtin_bswap32(v) : 0;
}
void W32(uint32_t a, uint32_t v) {
  const uint32_t be = __builtin_bswap32(v);
  SafeCopy(g_base + a, &be, 4);
}

// Committed guest ranges seen this pass (VirtualQuery over the 4 GB guest arena is slow: thousands of calls per
// pass made every frame of the pass take seconds). Cleared at the start of each pass.
std::vector<std::pair<uint32_t, uint32_t>> g_committed;  // [start, end)
std::vector<std::pair<uint32_t, uint32_t>> g_uncommitted;

bool Readable(uint32_t a, uint32_t n = 4) {
  if (a < 0x10000000u || a > 0xFFFF0000u) return false;
  const uint32_t end = a + n;
  for (const auto& [s, e] : g_committed)
    if (a >= s && end <= e) return true;
  for (const auto& [s, e] : g_uncommitted)
    if (a >= s && a < e) return false;
  MEMORY_BASIC_INFORMATION mbi;
  if (!VirtualQuery(g_base + a, &mbi, sizeof(mbi))) return false;
  const uint64_t rs = uint64_t(reinterpret_cast<uint8_t*>(mbi.BaseAddress) - g_base);
  const uint32_t s = uint32_t(rs), e = uint32_t(std::min<uint64_t>(rs + mbi.RegionSize, 0xFFFFFFFFull));
  if (mbi.State != MEM_COMMIT) {
    g_uncommitted.emplace_back(s, e);
    return false;
  }
  g_committed.emplace_back(s, e);
  return end <= e;
}

// A guest string, copied (safely, 64 bytes at a time up to its NUL) into one of a few rotating buffers: callers
// compare or copy it right away.
std::string_view Str(uint32_t a) {
  if (!a || !Readable(a, 1)) return {};
  static thread_local char buffers[4][1025];
  static thread_local int next = 0;
  char* out = buffers[next = (next + 1) & 3];
  size_t len = 0;
  while (len < 1024) {
    char chunk[64];
    const size_t n = std::min<size_t>(64, 1024 - len);
    if (!SafeCopy(chunk, g_base + a + len, n)) break;
    const void* nul = std::memchr(chunk, 0, n);
    const size_t take = nul ? size_t(static_cast<const char*>(nul) - chunk) : n;
    std::memcpy(out + len, chunk, take);
    len += take;
    if (nul) break;
  }
  return std::string_view(out, len);
}

// Port strings live in a guest heap block for the whole run (menus keep pointers to them).
uint32_t Intern(const std::string& s) {
  static std::unordered_map<std::string, uint32_t> interned;
  static uint32_t arena = 0, used = 0;
  constexpr uint32_t kArena = 64 * 1024;
  if (auto it = interned.find(s); it != interned.end()) return it->second;
  if (!arena || used + s.size() + 1 > kArena) {
    arena = REX_KERNEL_MEMORY()->SystemHeapAlloc(kArena);
    used = 0;
    if (!arena) return 0;
  }
  const uint32_t p = arena + used;
  std::memcpy(g_base + p, s.c_str(), s.size() + 1);
  used += uint32_t(s.size() + 1 + 3) & ~3u;
  interned[s] = p;
  return p;
}

// Every pool slot holding a menu of this name: the loaded asset and the live copy the UI builds from it (its items
// in the UI's own heap) both exist while the menu is loaded.
// The whole pool is scanned every few seconds; in between, the slots found last time are checked by name.
std::vector<uint32_t> FindMenus(std::string_view name) {
  struct Cached {
    std::vector<uint32_t> slots;
    uint32_t pass = 0;
  };
  static std::unordered_map<std::string, Cached> cache;
  Cached& c = cache[std::string(name)];
  const bool rescan = (c.pass++ % 16) == 0;  // every 8 s at two passes a second
  if (!rescan) {
    std::vector<uint32_t> out;
    for (uint32_t m : c.slots)
      if (Readable(m, kMenuSize) && Str(U32(m)) == name) out.push_back(m);
    return out;
  }
  auto& slots = c.slots;
  slots.clear();
  for (int k = -kMenuSlotsAround; k <= kMenuSlotsAround; ++k) {
    const uint32_t m = kMenuPoolAnchor + uint32_t(k * int(kMenuSize));
    if (!Readable(m, kMenuSize)) continue;
    if (Str(U32(m)) == name && U32(m + 188) < 1024) slots.push_back(m);
  }
  return slots;
}

struct Row {
  const char* old_dvar;       // the row's choice item is found by the dvar it was bound to
  const char* dvar;           // port dvar
  std::vector<std::pair<const char*, const char*>> choices;  // label, value
};

const std::map<std::string, std::string> kTextReplace = {
    {"@MENU_STEREO_3D_SETTINGS_CAPS", "PC PORT SETTINGS"},
    {"@PLATFORM_3D_WARNING_TITLE_CAPS", "BLACK OPS RECOMP"},
    {"@PLATFORM_3D_WARNING_TEXT",
     "Graphics settings added by the PC port, kept for the next start. Cheats: pause menu > Options during a game."},
    {"@MENU_STEREO_3D_CAPS", "GRAPHICS"},
    {"@MENU_DRAW_CROSSHAIR", "GOD MODE"},
};

const std::vector<Row> kRows = {
    {"r_stereo3DOn", "bo1zm_graphics",
     {{"LOWEST", "lowest"}, {"LOW", "low"}, {"XBOX 360", "360"}, {"HIGH", "high"}, {"ULTRA", "ultra"}}},
    {"cg_drawCrosshair3D", "bo1zm_god", {{"OFF", "0"}, {"ON", "1"}}},
};

// Hint lines, by a word in the localized key they replace.
std::string HintFor(std::string_view key) {
  if (key.find("STEREO_3D_SETTINGS") != std::string_view::npos)
    return "Graphics presets added by the PC port (cheats: pause menu > Options during a game).";
  if (key.find("STEREO") != std::string_view::npos)
    return "Lowest / Low: fewer shadows and lights, faster. Xbox 360: as the console. High / Ultra: more detail.";
  if (key.find("CROSSHAIR") != std::string_view::npos) return "Players take no damage.";
  return {};
}

// Rewrites `set ui_hint_text "@KEY"` in an action script.
uint32_t RewriteHints(std::string_view action) {
  std::string out(action);
  bool changed = false;
  size_t at = 0;
  constexpr std::string_view kSet = "ui_hint_text \"";
  while ((at = out.find(kSet, at)) != std::string::npos) {
    const size_t q1 = at + kSet.size();
    const size_t q2 = out.find('"', q1);
    if (q2 == std::string::npos) break;
    const std::string hint = HintFor(std::string_view(out).substr(q1, q2 - q1));
    if (!hint.empty()) {
      out.replace(q1, q2 - q1, hint);
      changed = true;
    }
    at = q1;
  }
  return changed ? Intern(out) : 0;
}

// Dvars the page's expressions test (rows greyed out or hidden unless 3D is on and available): read a dvar that is
// always 1 instead.
const std::map<std::string, std::string> kDvarReplace = {
    {"r_stereo3DOn", "bo1zm_one"},
    {"r_stereo3DAvailable", "bo1zm_one"},
};

// String constants of an expression (ExpressionStatement at `exp`).
void PatchExpr(uint32_t exp, const std::map<std::string, std::string>& map) {
  if (!exp || !Readable(exp, 16)) return;
  const uint32_t n = U32(exp + 8), rpn = U32(exp + 12);
  for (uint32_t k = 0; k < n && k < 64 && Readable(rpn + 12 * k, 12); ++k) {
    if (U32(rpn + 12 * k) != 0 || U32(rpn + 12 * k + 4) != 2) continue;  // RPN_CONSTANT, string
    if (auto it = map.find(std::string(Str(U32(rpn + 12 * k + 8)))); it != map.end())
      W32(rpn + 12 * k + 8, Intern(it->second));
  }
}

void PatchTexts(uint32_t item) {
  const uint32_t td = U32(item + 204);
  if (!td || !Readable(td, 140)) return;
  if (auto it = kTextReplace.find(std::string(Str(U32(td + 128)))); it != kTextReplace.end())
    W32(td + 128, Intern(it->second));
  PatchExpr(U32(td + 132), kTextReplace);
}

void PatchHandlers(uint32_t handler, bool dvars) {
  for (int h = 0; handler && h < 32 && Readable(handler, 12); ++h, handler = U32(handler + 8)) {
    uint32_t script = U32(handler + 4);
    for (int s = 0; script && s < 64 && Readable(script, 44); ++s, script = U32(script + 40)) {
      if (dvars) PatchExpr(script + 4, kDvarReplace);  // the script's condition
      const std::string_view action = Str(U32(script + 28));
      if (action.empty()) continue;
      // The 3D row opened an on/off confirmation popup instead of editing its value in place.
      if (dvars && (action.find("open options_3d_on") != std::string_view::npos ||
                    action.find("open options_3d_off") != std::string_view::npos)) {
        W32(script + 28, Intern(";"));
        continue;
      }
      if (const uint32_t p = RewriteHints(action)) W32(script + 28, p);
    }
  }
}

void PatchRow(uint32_t item, const Row& row) {
  const uint32_t td = U32(item + 204);
  if (!td || !Readable(td, 140)) return;
  const uint32_t focus = U32(td + 136);
  if (!focus || !Readable(focus, 8)) return;
  const uint32_t multi = U32(focus + 4);
  if (!multi || !Readable(multi, 396)) return;
  W32(item + 188, Intern(row.dvar));
  uint32_t i = 0;
  for (const auto& [label, value] : row.choices) {
    W32(multi + 4 * i, Intern(label));
    W32(multi + 128 + 4 * i, Intern(value));
    float f = float(i);
    uint32_t bits;
    std::memcpy(&bits, &f, 4);
    W32(multi + 256 + 4 * i, bits);
    ++i;
  }
  W32(multi + 384, i);
  W32(multi + 388, 0);  // actionOnEnterPressOnly off: A edits the value in place (the 3D row had it on)
  W32(multi + 392, 1);  // string values
}

// The Options row that opens the page keeps the 3D on/off choice item: one blank choice on a dvar that is always 1.
const std::vector<Row> kOptionsRows = {
    {"r_stereo3DOn", "bo1zm_one", {{"", "1"}}},
};

// Applies the page rewrite. It is re-applied twice a second (every step only replaces the game's original strings,
// so a second pass changes nothing): zones reload menus at the same addresses, and parts of a menu can come back
// from its asset after the first pass. `page`: the port's own page (its 3D tests are neutralised too).
void PatchMenuAt(uint32_t menu, std::string_view name, const std::vector<Row>& rows, bool page);

void PatchMenu(std::string_view name, const std::vector<Row>& rows, bool page) {
  for (const uint32_t menu : FindMenus(name)) PatchMenuAt(menu, name, rows, page);
}

void PatchMenuAt(uint32_t menu, std::string_view name, const std::vector<Row>& rows, bool page) {
  struct Done {
    uint32_t items = 0;
    uint32_t passes = 0;
  };
  static std::unordered_map<uint32_t, Done> done;  // menu slot -> items array last patched
  const uint32_t items = U32(menu + 416), count = U32(menu + 188);
  if (!Readable(items, 4 * count)) return;
  Done& d = done[menu];
  const bool first = d.items != items;
  if (!first && (++d.passes % 16) != 0) return;  // patched already: check again every 8 s
  d.items = items;
  for (uint32_t i = 0; i < count; ++i) {
    const uint32_t item = U32(items + 4 * i);
    if (!Readable(item, 280)) continue;
    PatchTexts(item);
    PatchHandlers(U32(item + 268), page);
    if (page) PatchExpr(item + 216, kDvarReplace);  // visibleExp
    if (U32(item + 176) == kItemMulti) {
      const std::string_view dvar = Str(U32(item + 188));
      for (const auto& row : rows)
        if (dvar == row.old_dvar) {
          PatchRow(item, row);
          break;
        }
    }
  }
  if (first) REXLOG_INFO("bo1zm: menu {} at {:08X} rewritten for the port ({} items)", name, menu, count);
}

// --- rows: cloning and layout ------------------------------------------------------------------------------------
//
// A menu row is 6 items (two backgrounds, the "select" prompt, the label and its highlighted copy, the choice item).
// The UI keeps a row's items and everything they point to (text, expressions, event scripts, choice list, animation
// states) in one contiguous block, so a row is cloned by copying the block and moving every pointer that points
// inside it. Each clone then gets its own item names (the highlight animations find items by name), highlight number
// (ui_highlight, tested by the rows' visible expressions), label, choices, hint and position (rects and the rects of
// the animation states).
//
// Main menu > Options > PC PORT SETTINGS: GRAPHICS only (the page's GOD MODE row is taken out).
// Pause menu > Options: PC PORT SETTINGS (single player: the hidden 3D row; split screen: a copy of BRIGHTNESS
// below it) opens `ingame_difficulty` (Campaign's lower-difficulty popup, loaded in every match and unused in
// Zombies), enlarged and refilled with 8 rows cloned from the Options' PLAYER NAME INDICATOR row: GRAPHICS and the
// cheats.

struct PageRow {
  const char* label;
  const char* dvar;
  std::vector<std::pair<const char*, const char*>> choices;
  const char* hint;
};

const std::vector<PageRow> kIngameRows = {
    {"GRAPHICS", "bo1zm_graphics",
     {{"LOWEST", "lowest"}, {"LOW", "low"}, {"XBOX 360", "360"}, {"HIGH", "high"}, {"ULTRA", "ultra"}}, ""},
    {"GOD MODE", "bo1zm_god", {{"OFF", "0"}, {"ON", "1"}}, ""},
    {"INFINITE AMMO", "bo1zm_ammo", {{"OFF", "0"}, {"ON", "1"}}, ""},
    {"FIELD OF VIEW", "bo1zm_fov", {{"65", "65"}, {"75", "75"}, {"80", "80"}, {"90", "90"}, {"100", "100"}}, ""},
    {"MOVE SPEED", "bo1zm_speed", {{"NORMAL", "190"}, {"FAST", "250"}, {"FASTER", "320"}}, ""},
    {"JUMP HEIGHT", "bo1zm_jump", {{"NORMAL", "39"}, {"HIGH", "80"}, {"MOON", "200"}}, ""},
    {"UNLIMITED SPRINT", "bo1zm_sprint", {{"OFF", "0"}, {"ON", "1"}}, ""},
    {"THIRD PERSON", "bo1zm_thirdperson", {{"OFF", "0"}, {"ON", "1"}}, ""},
};

constexpr float kRowSpacing = 19.0f;  // rows sit 19 units apart
constexpr const char* kIngamePage = "ingame_difficulty";

float F32(uint32_t a) {
  const uint32_t bits = U32(a);
  float f;
  std::memcpy(&f, &bits, 4);
  return f;
}
void WF32(uint32_t a, float f) {
  uint32_t bits;
  std::memcpy(&bits, &f, 4);
  W32(a, bits);
}

// Moves an item and its animation states (rect +4, rectClient +28; UIAnimInfo: count +0, states** +4, current +8,
// next +116; animParamsDef_t 108 bytes, rectClient at +4).
// rect is on screen; rectClient and the animation states' rects are relative to the menu's rect (the UI sets
// rect = menu rect + rectClient when the menu opens), so an item moved to another menu also gets (cdx, cdy) =
// old menu origin - new menu origin on those.
void ShiftItem(uint32_t item, float dx, float dy, float cdx = 0, float cdy = 0) {
  auto shift_by = [&](uint32_t rect, float x, float y) {
    WF32(rect, F32(rect) + x);
    WF32(rect + 4, F32(rect + 4) + y);
  };
  auto shift = [&](uint32_t rect) { shift_by(rect, dx + cdx, dy + cdy); };
  shift_by(item + 4, dx, dy);
  shift(item + 28);
  const uint32_t ai = U32(item + 272);
  if (!ai || !Readable(ai, 232)) return;
  const uint32_t n = U32(ai), states = U32(ai + 4);
  for (uint32_t s = 0; s < n && s < 16 && Readable(states + 4 * s, 4); ++s) {
    const uint32_t st = U32(states + 4 * s);
    if (st && Readable(st, 108)) shift(st + 4);
  }
  for (uint32_t cur : {ai + 8, ai + 116})
    if (U32(cur)) shift(cur + 4);
}

// Integer constants equal to `from` in an expression become `to` (the row's highlight number).
void RenumberExpr(uint32_t exp, uint32_t from, uint32_t to) {
  if (!Readable(exp, 16)) return;
  const uint32_t n = U32(exp + 8), rpn = U32(exp + 12);
  for (uint32_t k = 0; k < n && k < 64 && Readable(rpn + 12 * k, 12); ++k)
    if (U32(rpn + 12 * k) == 0 && U32(rpn + 12 * k + 4) == 0 && U32(rpn + 12 * k + 8) == from)
      W32(rpn + 12 * k + 8, to);
}

std::string ReplaceAll(std::string s, std::string_view from, std::string_view to) {
  for (size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size()) s.replace(at, from.size(), to);
  return s;
}

std::string SetHint(std::string s, std::string_view hint) {
  constexpr std::string_view kSet = "ui_hint_text \"";
  const size_t at = s.find(kSet);
  if (at == std::string::npos) return s;
  const size_t q1 = at + kSet.size(), q2 = s.find('"', q1);
  if (q2 != std::string::npos) s.replace(q1, q2 - q1, hint);
  return s;
}

// Calls fn(script) for every event script of an item.
template <typename Fn>
void ForEachScript(uint32_t item, Fn fn) {
  for (uint32_t h = U32(item + 268), hn = 0; h && hn < 32 && Readable(h, 12); h = U32(h + 8), ++hn)
    for (uint32_t s = U32(h + 4), sn = 0; s && sn < 64 && Readable(s, 44); s = U32(s + 40), ++sn) fn(h, s);
}

// The row's highlight number, from its choice item's onFocus ("setLocalVarInt ui_highlight N").
uint32_t HighlightNumber(uint32_t multi) {
  uint32_t number = 0;
  ForEachScript(multi, [&](uint32_t, uint32_t s) {
    const std::string_view a = Str(U32(s + 28));
    const size_t at = a.find("ui_highlight ");
    if (at != std::string_view::npos && !number) number = uint32_t(std::atoi(std::string(a.substr(at + 13, 4)).c_str()));
  });
  return number;
}

struct RowBlock {
  uint32_t index = 0;  // first item of the row in the menu's item array
  uint32_t start = 0, end = 0;
};

// The row whose choice item is bound to `dvar`: its 6 items and their block [first item, next item).
bool FindRowBlock(uint32_t items, uint32_t count, std::string_view dvar, RowBlock* out) {
  for (uint32_t i = 5; i + 1 < count; ++i) {
    const uint32_t it = U32(items + 4 * i);
    if (U32(it + 176) != kItemMulti || Str(U32(it + 188)) != dvar) continue;
    out->index = i - 5;
    out->start = U32(items + 4 * (i - 5));
    out->end = U32(items + 4 * (i + 1));
    uint32_t prev = out->start;
    for (uint32_t k = i - 4; k <= i; ++k) {  // the row's items lie in order inside the block
      const uint32_t a = U32(items + 4 * k);
      if (a <= prev || a >= out->end) return false;
      prev = a;
    }
    return out->end > out->start && out->end - out->start < 0x10000;
  }
  return false;
}

// Clones the row block `src` (in menu `src_menu`) into `menu`: returns its 6 items in order (empty on failure).
std::vector<uint32_t> CloneRow(uint32_t src_menu_addr, uint32_t src_items, const RowBlock& src,
                               std::string_view src_menu, uint32_t menu,
                               std::string_view menu_name, uint32_t number, const std::string& name,
                               const PageRow& row, float x, float y, bool client_coords = false) {
  const uint32_t size = src.end - src.start;
  const uint32_t src_multi = U32(src_items + 4 * (src.index + 5));
  const std::string old_name(Str(U32(src_multi)));
  const uint32_t old_number = HighlightNumber(src_multi);
  if (old_name.empty() || !old_number) return {};
  // x, y are centred coordinates (horzAlign/vertAlign 2); a row aligned to the left edge (1) of the 640x480 virtual
  // screen counts x from there.
  // client_coords: x, y are the rectClient position in the target menu (same layout as the source menu).
  if (!client_coords && U32(src_multi + 20) == 1) x += 320.0f;
  if (!client_coords && U32(src_multi + 24) == 1) y += 240.0f;
  const float dx = client_coords ? x - F32(src_multi + 28) : x - F32(src_multi + 4);
  const float dy = client_coords ? y - F32(src_multi + 32) : y - F32(src_multi + 8);
  const uint32_t copy = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
  if (!copy) return {};
  if (!SafeCopy(g_base + copy, g_base + src.start, size)) return {};
  const uint32_t delta = copy - src.start;
  for (uint32_t w = 0; w + 4 <= size; w += 4) {
    const uint32_t v = U32(copy + w);
    if (v >= src.start && v < src.end) W32(copy + w, v + delta);
  }
  const uint32_t name_ptr = Intern(name);
  std::vector<uint32_t> out;
  for (uint32_t k = 0; k < 6; ++k) {
    const uint32_t it = U32(src_items + 4 * (src.index + k)) + delta;
    out.push_back(it);
    if (Str(U32(it)) == old_name) W32(it, name_ptr);
    W32(it + 208, menu);  // parent
    // rectClient (and the animation states) end up at the target relative to the new menu's origin.
    const float cdx = client_coords ? 0.0f : (x - F32(menu + 4) - F32(src_multi + 28)) - dx;
    const float cdy = client_coords ? 0.0f : (y - F32(menu + 8) - F32(src_multi + 32)) - dy;
    ShiftItem(it, dx, dy, cdx, cdy);
    RenumberExpr(it + 216, old_number, number);  // visibleExp
    RenumberExpr(it + 248, old_number, number);  // forecolorAExp
    const uint32_t td = U32(it + 204);
    if (td && Readable(td, 140) && U32(it + 176) != kItemMulti) {  // label text
      const uint32_t exp = U32(td + 132);
      if (exp && Readable(exp, 16) && U32(exp + 8) && U32(U32(exp + 12)) == 0 && U32(U32(exp + 12) + 4) == 2)
        W32(U32(exp + 12) + 8, Intern(row.label));
    }
    ForEachScript(it, [&](uint32_t, uint32_t s) {
      RenumberExpr(s + 4, old_number, number);
      const std::string_view action = Str(U32(s + 28));
      if (action.empty()) return;
      std::string a = ReplaceAll(std::string(action), "ui_highlight " + std::to_string(old_number),
                                 "ui_highlight " + std::to_string(number));
      a = ReplaceAll(a, "\"" + old_name + "\"", "\"" + name + "\"");
      a = ReplaceAll(a, "ui_animate " + std::string(src_menu) + " ", "ui_animate " + std::string(menu_name) + " ");
      if (*row.hint) a = SetHint(a, row.hint);
      if (a != action) W32(s + 28, Intern(a));
    });
    if (U32(it + 176) == kItemMulti && row.dvar) PatchRow(it, Row{"", row.dvar, row.choices});
  }
  return out;
}

constexpr const char* kIngamePageName = "ingame_difficulty";

// A choice row made into the PC PORT SETTINGS entry: one blank choice on a dvar that is always 1, and A runs the
// row's action (open the in-match page) instead of editing the value.
void MakeOpenerRow(uint32_t multi) {
  PatchRow(multi, Row{"", "bo1zm_one", {{"", "1"}}});
  const uint32_t focus = U32(U32(multi + 204) + 136);
  W32(U32(focus + 4) + 388, 1);  // actionOnEnterPressOnly
  bool set = false;
  ForEachScript(multi, [&](uint32_t handler, uint32_t s) {
    if (set || Str(U32(handler)) != "action") return;
    W32(s + 28, Intern(std::string("play \"uin_navigation_click\" ; open ") + kIngamePageName + " ;"));
    set = true;
  });
}

// Split screen uses the same Options menu (`ingameoptions`) in another layout: the list ends with BRIGHTNESS, the
// SELECT SAVE DEVICE and 3D rows below it are hidden (so the PC PORT SETTINGS entry made from the 3D row is too).
// In a split-screen match the BRIGHTNESS row that ends that layout (bg, bg, select prompt, button, label) is cloned
// one row lower as PC PORT SETTINGS, opening the in-match page. Not in single player: there SELECT SAVE DEVICE sits
// in that place. The menu is reloaded with each match, so the choice is made per match.
void AddSplitscreenOpener() {
  double players = 0;
  if (!bo1zm::DvarNumber("splitscreen_playerCount", &players) || players < 2) return;
  for (const uint32_t menu : FindMenus("ingameoptions")) {
    const uint32_t items = U32(menu + 416), count = U32(menu + 188);
    if (!Readable(items, 4 * count) || U32(U32(items) + 208) != menu) continue;  // the copy the UI uses
    // Added already?
    bool added = false;
    for (uint32_t i = 0; i < count && !added; ++i) added = Str(U32(U32(items + 4 * i))) == "bo1zm_split_opener";
    if (added) continue;
    // The lowest BRIGHTNESS button and its row block (button = 4th of 5 items).
    uint32_t button = 0;
    float y = -1e9f;
    for (uint32_t i = 3; i + 2 < count; ++i) {
      const uint32_t it = U32(items + 4 * i);
      if (U32(it + 176) != 3) continue;
      const uint32_t td = U32(it + 204);
      if (!td || !Readable(td, 140)) continue;
      const uint32_t exp = U32(td + 132);
      if (!exp || !Readable(exp, 16) || !U32(exp + 8) || U32(U32(exp + 12) + 4) != 2) continue;
      if (Str(U32(U32(exp + 12) + 8)) == "@MENU_BRIGHTNESS_CAPS" && F32(it + 32) > y) {
        y = F32(it + 32);
        button = i;
      }
    }
    if (!button) continue;
    const uint32_t start = U32(items + 4 * (button - 3)), end = U32(items + 4 * (button + 2));
    if (end <= start || end - start > 0x10000) continue;
    const uint32_t old_number = HighlightNumber(U32(items + 4 * button));
    if (!old_number) continue;
    const uint32_t size = end - start;
    const uint32_t copy = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
    if (!copy) continue;
    if (!SafeCopy(g_base + copy, g_base + start, size)) continue;
    const uint32_t delta = copy - start;
    for (uint32_t w = 0; w + 4 <= size; w += 4) {
      const uint32_t v = U32(copy + w);
      if (v >= start && v < end) W32(copy + w, v + delta);
    }
    constexpr uint32_t kNumber = 60;
    std::vector<uint32_t> row;
    for (uint32_t k = 0; k < 5; ++k) {
      const uint32_t it = U32(items + 4 * (button - 3 + k)) + delta;
      row.push_back(it);
      if (k == 3) W32(it, Intern("bo1zm_split_opener"));
      ShiftItem(it, 0, kRowSpacing);
      RenumberExpr(it + 216, old_number, kNumber);
      RenumberExpr(it + 248, old_number, kNumber);
      const uint32_t td = U32(it + 204);
      if (td && Readable(td, 140)) {
        const uint32_t exp = U32(td + 132);
        if (exp && Readable(exp, 16) && U32(exp + 8) && U32(U32(exp + 12) + 4) == 2 &&
            Str(U32(U32(exp + 12) + 8)) == "@MENU_BRIGHTNESS_CAPS")
          W32(U32(exp + 12) + 8, Intern("PC PORT SETTINGS"));
      }
      ForEachScript(it, [&](uint32_t, uint32_t s) {
        RenumberExpr(s + 4, old_number, kNumber);
        const std::string_view action = Str(U32(s + 28));
        if (action.empty()) return;
        std::string a = ReplaceAll(std::string(action), "ui_highlight " + std::to_string(old_number),
                                   "ui_highlight " + std::to_string(kNumber));
        a = ReplaceAll(a, "open ingameoptions_brightness", std::string("open ") + kIngamePageName);
        a = SetHint(a, "Graphics and cheats for this game.");
        if (a != action) W32(s + 28, Intern(a));
      });
    }
    std::vector<uint32_t> out;
    for (uint32_t i = 0; i <= button + 1; ++i) out.push_back(U32(items + 4 * i));  // after BRIGHTNESS
    out.insert(out.end(), row.begin(), row.end());
    for (uint32_t i = button + 2; i < count; ++i) out.push_back(U32(items + 4 * i));
    const uint32_t array = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t(4 * out.size()));
    if (!array) continue;
    for (size_t i = 0; i < out.size(); ++i) W32(array + 4 * uint32_t(i), out[i]);
    W32(menu + 416, array);
    W32(menu + 188, uint32_t(out.size()));
    REXLOG_INFO("bo1zm: ingameoptions at {:08X} (split screen): PC PORT SETTINGS added below BRIGHTNESS", menu);
  }
}

// Main menu page: GRAPHICS only, in the place of the last row (just above the hint line).
void TrimFrontEndPage(uint32_t menu) {
  const uint32_t items = U32(menu + 416), count = U32(menu + 188);
  if (count != 27 || !Readable(items, 4 * count)) return;  // trimmed already, or not the page we know
  if (U32(U32(items) + 208) != menu) return;               // only the live copy (its items' parent)
  RowBlock graphics, god;
  if (!FindRowBlock(items, count, "bo1zm_graphics", &graphics) || !FindRowBlock(items, count, "bo1zm_god", &god) ||
      god.index != graphics.index + 6) {
    return;  // the first pass (labels, dvars) has not run on this copy yet
  }
  const float dy = F32(U32(items + 4 * (god.index + 5)) + 8) - F32(U32(items + 4 * (graphics.index + 5)) + 8);
  for (uint32_t k = 0; k < 6; ++k) ShiftItem(U32(items + 4 * (graphics.index + k)), 0, dy);
  std::vector<uint32_t> out;
  for (uint32_t i = 0; i < count; ++i)
    if (i < god.index || i >= god.index + 6) out.push_back(U32(items + 4 * i));
  const uint32_t array = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t(4 * out.size()));
  if (!array) return;
  for (size_t i = 0; i < out.size(); ++i) W32(array + 4 * uint32_t(i), out[i]);
  W32(menu + 416, array);
  W32(menu + 188, uint32_t(out.size()));
  REXLOG_INFO("bo1zm: PC PORT SETTINGS page (main menu): GRAPHICS");
}

// The source of the in-match page's rows: the Options' PLAYER NAME INDICATOR row (in a match), shown in both
// layouts (single player and split screen), unlike the 3D row.
bool FindIngameSourceRow(uint32_t* src_menu, std::string* src_name, uint32_t* src_items, RowBlock* block) {
  for (const char* name : {"ingameoptions"}) {
    for (const uint32_t m : FindMenus(name)) {
      const uint32_t items = U32(m + 416), count = U32(m + 188);
      if (!Readable(items, 4 * count) || U32(U32(items) + 208) != m) continue;  // the copy the UI uses
      if (FindRowBlock(items, count, "team_indicator", block)) {
        *src_menu = m;
        *src_name = name;
        *src_items = items;
        return true;
      }
    }
  }
  return false;
}

// The in-match page: `ingame_difficulty` enlarged (frame, title) and refilled with the port's rows.
void BuildIngamePage() {
  uint32_t src_menu = 0, src_items = 0;
  std::string src_name;
  RowBlock src;
  if (!FindIngameSourceRow(&src_menu, &src_name, &src_items, &src)) return;
  for (const uint32_t menu : FindMenus(kIngamePage)) {
    const uint32_t items = U32(menu + 416), count = U32(menu + 188);
    if (count != 27 || !Readable(items, 4 * count)) continue;  // built already, or not the popup we know
    // Frame: dim (0), box (1), box image (2), title (3). The popup's text and buttons (4..26) are left out.
    constexpr float kX = -200, kW = 400, kTop = -112, kH = 222;
    auto set_rect = [&](uint32_t rect, float x, float y, float w, float h) {
      WF32(rect, x);
      WF32(rect + 4, y);
      WF32(rect + 8, w);
      WF32(rect + 12, h);
    };
    // (The menu's own rect stays: the UI moves every item by the menu's offset from its initial rect.)
    const float mx = F32(menu + 4), my = F32(menu + 8);  // rectClient is relative to the menu
    for (uint32_t k : {1u, 2u}) {
      const uint32_t it = U32(items + 4 * k);
      set_rect(it + 4, kX, kTop, kW, k == 2 ? kH - 2 : kH);
      set_rect(it + 28, kX - mx, kTop - my, kW, k == 2 ? kH - 2 : kH);
    }
    const uint32_t title = U32(items + 12);
    set_rect(title + 4, kX + 15, kTop + 15, kW - 30, 20);
    set_rect(title + 28, kX + 15 - mx, kTop + 15 - my, kW - 30, 20);
    const uint32_t td = U32(title + 204);
    if (td && Readable(td, 140)) {
      const uint32_t exp = U32(td + 132);
      if (exp && Readable(exp, 16) && U32(exp + 8)) W32(U32(exp + 12) + 8, Intern("PC PORT SETTINGS"));
    }
    // The popup's own scripts: B went back to the pause menu ("close self ; open pausedmenu ; close self ;") over the
    // still open Options, and it toggled the blur that Options keeps on. Now it only closes, back to Options.
    for (uint32_t h = U32(menu + 292), hn = 0; h && hn < 32 && Readable(h, 12); h = U32(h + 8), ++hn) {
      for (uint32_t s = U32(h + 4), sn = 0; s && sn < 64 && Readable(s, 44); s = U32(s + 40), ++sn) {
        const std::string_view action = Str(U32(s + 28));
        if (action.empty()) continue;
        std::string a = ReplaceAll(std::string(action), "open pausedmenu ;", "");
        a = ReplaceAll(a, "deactivateBlur ;", ";");
        a = ReplaceAll(a, "activateBlur ;", ";");
        if (a != action) W32(s + 28, Intern(a));
      }
    }
    std::vector<uint32_t> out = {U32(items), U32(items + 4), U32(items + 8), title};
    const float row_x = -143.5f, first_y = kTop + 50;  // rows (375 wide with their backgrounds) centred in the box
    for (size_t r = 0; r < kIngameRows.size(); ++r) {
      const auto row = CloneRow(src_menu, src_items, src, src_name, menu, kIngamePage, 40 + uint32_t(r),
                                "bo1zm_ingame_" + std::to_string(r), kIngameRows[r], row_x,
                                first_y + float(r) * kRowSpacing);
      if (row.size() != 6) return;
      out.insert(out.end(), row.begin(), row.end());
    }
    const uint32_t array = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t(4 * out.size()));
    if (!array) return;
    for (size_t i = 0; i < out.size(); ++i) W32(array + 4 * uint32_t(i), out[i]);
    W32(menu + 416, array);
    W32(menu + 188, uint32_t(out.size()));
    REXLOG_INFO("bo1zm: PC PORT SETTINGS page (in a match) at {:08X}: {} rows", menu, kIngameRows.size());
  }
}

// In a match: the Options row bound to bo1zm_god becomes PC PORT SETTINGS, which opens the in-match page.
void MakeIngameOpener() {
  bool page = false;  // only once the in-match page is there
  for (const uint32_t menu : FindMenus(kIngamePage)) page |= U32(menu + 188) != 27;
  if (!page) return;
  for (const char* name : {"ingameoptions", "ingameoptions_splitscreen"}) {
    for (const uint32_t m : FindMenus(name)) {
      const uint32_t items = U32(m + 416), count = U32(m + 188);
      RowBlock row;
      // Every copy of the row (the menu has two layouts).
      for (int n = 0; n < 4 && Readable(items, 4 * count) && FindRowBlock(items, count, "bo1zm_god", &row); ++n) {
      for (uint32_t k = 3; k < 5; ++k) {  // the two label items
        const uint32_t td = U32(U32(items + 4 * (row.index + k)) + 204);
        if (!td || !Readable(td, 140)) continue;
        const uint32_t exp = U32(td + 132);
        if (exp && Readable(exp, 16) && U32(exp + 8)) W32(U32(exp + 12) + 8, Intern("PC PORT SETTINGS"));
      }
      const uint32_t multi = U32(items + 4 * (row.index + 5));
      PatchRow(multi, Row{"", "bo1zm_one", {{"", "1"}}});
      const uint32_t focus = U32(U32(multi + 204) + 136);
      W32(U32(focus + 4) + 388, 1);  // actionOnEnterPressOnly: A runs the row's action
      bool set = false;
      ForEachScript(multi, [&](uint32_t handler, uint32_t s) {
        if (set || Str(U32(handler)) != "action") return;
        W32(s + 28, Intern(std::string("play \"uin_navigation_click\" ; open ") + kIngamePage + " ;"));
        set = true;
      });
      REXLOG_INFO("bo1zm: {} at {:08X}: PC PORT SETTINGS opens the in-match page", name, m);
      }
    }
  }
}

// --- dvars <-> settings --------------------------------------------------------------------------------------

std::filesystem::path SettingsPath() {
  wchar_t exe[MAX_PATH] = {};
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  return std::filesystem::path(exe).parent_path() / "bo1zm_menu.txt";
}

std::map<std::string, std::string> LoadSettings() {
  std::map<std::string, std::string> out;
  std::ifstream f(SettingsPath());
  std::string line;
  while (std::getline(f, line)) {
    const size_t eq = line.find('=');
    if (eq != std::string::npos) out[line.substr(0, eq)] = line.substr(eq + 1);
  }
  return out;
}

void SaveSettings(const std::map<std::string, std::string>& s) {
  std::ofstream f(SettingsPath());
  f << "# Written by the in-game PC PORT SETTINGS page.\n";
  for (const auto& [k, v] : s) f << k << '=' << v << '\n';
}

// A string dvar's value (dvars made by "set" are strings: type 7, value pointer at +24).
bool DvarString(const std::string& name, std::string* out) {
  const uint32_t d = bo1zm::FindDvar(name);
  if (!d) return false;
  if (U32(d + 16) != 7) {
    double v;
    if (!bo1zm::DvarNumber(name, &v)) return false;
    *out = std::to_string(int64_t(v));
    return true;
  }
  *out = std::string(Str(U32(d + 24)));
  return true;
}

void SyncSettings() {
  static bool loaded = false;
  static std::map<std::string, std::string> saved;
  if (!loaded) {
    loaded = true;
    saved = LoadSettings();
    if (auto it = saved.find("bo1zm_graphics"); it != saved.end())
      rex::cvar::SetFlagByName("bo1zm_graphics_preset", it->second);
  }
  const std::string preset = REXCVAR_GET(bo1zm_graphics_preset);
  std::string value;
  if (!DvarString("bo1zm_one", &value)) bo1zm::QueueCommand("set bo1zm_one 1");
  // Graphics: kept for the next start (bo1zm_menu.txt).
  if (!DvarString("bo1zm_graphics", &value)) {
    bo1zm::QueueCommand("set bo1zm_graphics " + preset);
  } else if (value != preset && !value.empty()) {
    rex::cvar::SetFlagByName("bo1zm_graphics_preset", value);
    saved = {{"bo1zm_graphics", value}};
    SaveSettings(saved);
    REXLOG_INFO("bo1zm: graphics preset {} (menu)", value);
  }

  // Cheats: per game, all players, not saved. Every match starts with them off (god mode: the bo1zm_god setting,
  // false unless the toml says otherwise). The port dvar's value is the game dvar's; a value other than the default
  // is kept set (maps reset some of these when they load), going back to the default sets it once. Only in a match:
  // the front end is a level too, and its main menu is drawn on a TV in the 3D scene (third person hid it).
  struct Cheat {
    const char* port;
    const char* game;  // nullptr: read by a patched script (bo1zm_script_patch.cpp)
    const char* def;
  };
  static const Cheat kCheats[] = {
      {"bo1zm_god", nullptr, "0"},          {"bo1zm_ammo", nullptr, "0"},
      {"bo1zm_fov", "cg_fov", "65"},         {"bo1zm_speed", "g_speed", "190"},
      {"bo1zm_jump", "jump_height", "39"},   {"bo1zm_sprint", "player_sprintUnlimited", "0"},
      {"bo1zm_thirdperson", "cg_thirdPerson", "0"},
  };
  std::string map;
  const bool in_match = DvarString("mapname", &map) && !map.empty() && map != "frontend";
  static std::string match_map;  // the map whose match the cheats belong to
  const bool new_match = in_match && map != match_map;
  match_map = in_match ? map : std::string();
  static std::map<std::string, std::string> seen;     // port dvar -> value last seen (for the log)
  static std::map<std::string, std::string> applied;  // port dvar -> value last applied to the game dvar
  for (const Cheat& c : kCheats) {
    const std::string def = (c.port == std::string_view("bo1zm_god") && REXCVAR_GET(bo1zm_god)) ? "1" : c.def;
    if (!DvarString(c.port, &value) || new_match) {
      bo1zm::QueueCommand(std::string("set ") + c.port + " " + def);
      seen[c.port] = def;
      if (new_match && c.game) {
        double current = 0;
        if (bo1zm::DvarNumber(c.game, &current) && std::fabs(current - std::atof(def.c_str())) > 1e-4)
          bo1zm::QueueCommand(std::string("set ") + c.game + " " + def);
        applied[c.port] = def;
      }
      continue;
    }
    if (value.empty()) continue;
    if (value != seen[c.port]) {
      REXLOG_INFO("bo1zm: {} = {} (menu)", c.port, value);
      seen[c.port] = value;
    }
    if (!c.game) continue;
    const std::string wanted = in_match ? value : def;
    std::string& last = applied[c.port];
    double current = 0;
    const bool registered = bo1zm::DvarNumber(c.game, &current);
    if (registered && (wanted != def || wanted != last) && std::fabs(current - std::atof(wanted.c_str())) > 1e-4)
      bo1zm::QueueCommand(std::string("set ") + c.game + " " + wanted);
    if (registered) last = wanted;
  }
  if (new_match) REXLOG_INFO("bo1zm: new match on {}: cheats off", map);
}

}  // namespace

REXCVAR_DEFINE_BOOL(bo1zm_menus, true, "BO1", "The PC PORT SETTINGS pages and the cheat settings (off: the game's menus)");

namespace bo1zm {
void MenusTick(uint8_t* base) {
  if (!REXCVAR_GET(bo1zm_menus)) return;
  static uint32_t frame = 0;
  if (++frame % 30 != 15) return;  // twice a second, between the options ticks
  g_base = base;
  static uint32_t pass = 0;
  if (pass++ % 16 == 0) {  // forget the committed ranges every 8 s (zones load and unload memory)
    g_committed.clear();
    g_uncommitted.clear();
  }
  const auto start = std::chrono::steady_clock::now();
  SyncSettings();
  PatchMenu("options_3d", kRows, true);
  for (const uint32_t menu : FindMenus("options_3d")) TrimFrontEndPage(menu);
  PatchMenu("options", kOptionsRows, false);
  // In a match: pause menu > Options > PC PORT SETTINGS opens the in-match page (graphics and cheats).
  PatchMenu("ingameoptions", kRows, true);
  PatchMenu("ingameoptions_splitscreen", kRows, true);
  BuildIngamePage();
  MakeIngameOpener();
  AddSplitscreenOpener();
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  if (ms > 10.0) REXLOG_WARN("bo1zm: menu pass took {:.1f} ms ({} regions)", ms, g_committed.size());
}
}  // namespace bo1zm
