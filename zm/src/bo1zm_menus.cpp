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

uint32_t U32(uint32_t a) { return __builtin_bswap32(*reinterpret_cast<uint32_t*>(g_base + a)); }
void W32(uint32_t a, uint32_t v) { *reinterpret_cast<uint32_t*>(g_base + a) = __builtin_bswap32(v); }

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

std::string_view Str(uint32_t a) {
  if (!a || !Readable(a, 1)) return {};
  const char* s = reinterpret_cast<const char*>(g_base + a);
  return std::string_view(s, strnlen(s, 1024));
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
    {"@PLATFORM_3D_WARNING_TEXT", "Settings added by the PC port. They apply right away and are kept for the next start."},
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
    return "Graphics presets and cheats added by the PC port.";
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

// --- more rows on the page --------------------------------------------------------------------------------------
//
// The page has two rows (GRAPHICS, GOD MODE). In the live copy of a menu the UI keeps each row's items and everything
// they point to (text, expressions, event scripts, choice list, animation states) in one contiguous block, so a row
// is cloned by copying GOD MODE's block and moving every pointer that points inside it. Each clone then gets its own
// item names (the highlight animations find items by name), highlight number (ui_highlight, tested by the rows'
// visible expressions), label, choices and hint, and all rows are moved to an 8-row layout (rects and the rects of
// the animation states). The new item array keeps navigation order: rows top to bottom, then the page's other items.

struct ExtraRow {
  const char* label;
  const char* dvar;
  std::vector<std::pair<const char*, const char*>> choices;
  const char* hint;
};

const std::vector<ExtraRow> kExtraRows = {
    {"INFINITE AMMO", "bo1zm_ammo", {{"OFF", "0"}, {"ON", "1"}}, "Weapons never run out of ammo."},
    {"FIELD OF VIEW", "bo1zm_fov", {{"65", "65"}, {"75", "75"}, {"80", "80"}, {"90", "90"}, {"100", "100"}},
     "65 is the Xbox 360's field of view."},
    {"MOVE SPEED", "bo1zm_speed", {{"NORMAL", "190"}, {"FAST", "250"}, {"FASTER", "320"}}, "How fast players move."},
    {"JUMP HEIGHT", "bo1zm_jump", {{"NORMAL", "39"}, {"HIGH", "80"}, {"MOON", "200"}}, "How high players jump."},
    {"UNLIMITED SPRINT", "bo1zm_sprint", {{"OFF", "0"}, {"ON", "1"}}, "Sprint without running out of breath."},
    {"THIRD PERSON", "bo1zm_thirdperson", {{"OFF", "0"}, {"ON", "1"}}, "Camera behind the player."},
};

constexpr float kRowSpacing = 19.0f;  // the two original rows sit 19 units apart (y 118.5 and 137.5)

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

// Moves an item and its animation states down by dy (rect +4, rectClient +28; UIAnimInfo: states** +4 (count +0),
// current +8, next +116; animParamsDef_t 108 bytes, rectClient at +4).
void ShiftItem(uint32_t item, float dy) {
  WF32(item + 8, F32(item + 8) + dy);
  WF32(item + 32, F32(item + 32) + dy);
  const uint32_t ai = U32(item + 272);
  if (!ai || !Readable(ai, 232)) return;
  const uint32_t n = U32(ai), states = U32(ai + 4);
  for (uint32_t s = 0; s < n && s < 16 && Readable(states + 4 * s, 4); ++s) {
    const uint32_t st = U32(states + 4 * s);
    if (st && Readable(st, 108)) WF32(st + 8, F32(st + 8) + dy);
  }
  for (uint32_t cur : {ai + 8, ai + 116})
    if (U32(cur)) WF32(cur + 8, F32(cur + 8) + dy);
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

// The block [first item, next row's first item) of the row whose choice item is bound to `dvar`: start index of the
// row's 6 items, block start and end. False if the layout is not the expected one.
bool FindRowBlock(uint32_t items, uint32_t count, std::string_view dvar, uint32_t* index, uint32_t* start,
                  uint32_t* end) {
  for (uint32_t i = 5; i + 1 < count; ++i) {
    const uint32_t it = U32(items + 4 * i);
    if (U32(it + 176) != kItemMulti || Str(U32(it + 188)) != dvar) continue;
    *index = i - 5;
    *start = U32(items + 4 * (i - 5));
    *end = U32(items + 4 * (i + 1));
    uint32_t prev = *start;
    for (uint32_t k = i - 4; k <= i; ++k) {  // the row's items lie in order inside the block
      const uint32_t a = U32(items + 4 * k);
      if (a <= prev || a >= *end) return false;
      prev = a;
    }
    return *end > *start && *end - *start < 0x10000;
  }
  return false;
}

void ExpandPage(uint32_t menu) {
  const uint32_t items = U32(menu + 416), count = U32(menu + 188);
  if (count != 27 || !Readable(items, 4 * count)) return;   // already expanded, or not the page we know
  if (U32(U32(items) + 208) != menu) return;                // only the live copy (its items' parent)
  uint32_t row1, s1, e1, row2, s2, e2;
  if (!FindRowBlock(items, count, "bo1zm_graphics", &row1, &s1, &e1) ||
      !FindRowBlock(items, count, "bo1zm_god", &row2, &s2, &e2) || row2 != row1 + 6) {
    return;  // the first pass (labels, dvars) has not run on this copy yet
  }
  const uint32_t size = e2 - s2;
  const std::string old_name(Str(U32(U32(items + 4 * (row2 + 5)))));  // the GOD MODE row's name (on its choice item)
  if (old_name.empty()) return;
  const uint32_t old_number = 15;            // its highlight number (onFocus: setLocalVarInt ui_highlight 15)
  const uint32_t total_rows = 2 + uint32_t(kExtraRows.size());
  const float bottom_y = F32(U32(items + 4 * (row2 + 5)) + 8);  // the GOD MODE row's y: the layout's last row
  auto row_dy = [&](uint32_t r, float from_y) { return bottom_y - float(total_rows - 1 - r) * kRowSpacing - from_y; };

  const float y1 = F32(U32(items + 4 * (row1 + 5)) + 8), y2 = bottom_y;
  std::vector<uint32_t> clones;  // cloned items, in order (made before the original rows move)

  for (size_t r = 0; r < kExtraRows.size(); ++r) {
    const ExtraRow& row = kExtraRows[r];
    const uint32_t copy = REX_KERNEL_MEMORY()->SystemHeapAlloc(size);
    if (!copy) return;
    std::memcpy(g_base + copy, g_base + s2, size);
    const uint32_t delta = copy - s2;
    for (uint32_t w = 0; w + 4 <= size; w += 4) {
      const uint32_t v = U32(copy + w);
      if (v >= s2 && v < e2) W32(copy + w, v + delta);
    }
    const uint32_t number = 16 + uint32_t(r);
    const std::string name = "options_3d_PORT_" + std::to_string(r + 3);
    const uint32_t name_ptr = Intern(name);
    const float dy = row_dy(uint32_t(r) + 2, y2);
    for (uint32_t k = 0; k < 6; ++k) {
      const uint32_t it = U32(items + 4 * (row2 + k)) + delta;
      clones.push_back(it);
      if (Str(U32(it)) == old_name) W32(it, name_ptr);
      ShiftItem(it, dy);
      RenumberExpr(it + 216, old_number, number);  // visibleExp
      RenumberExpr(it + 248, old_number, number);  // forecolorAExp
      // Label text
      const uint32_t td = U32(it + 204);
      if (td && Readable(td, 140) && U32(it + 176) != kItemMulti) {
        const uint32_t exp = U32(td + 132);
        if (exp && Readable(exp, 16) && U32(exp + 8) && U32(U32(exp + 12)) == 0 && U32(U32(exp + 12) + 4) == 2)
          W32(U32(exp + 12) + 8, Intern(row.label));
      }
      // Event scripts: highlight number, item name, hint
      for (uint32_t h = U32(it + 268), hn = 0; h && hn < 32 && Readable(h, 12); h = U32(h + 8), ++hn) {
        for (uint32_t s = U32(h + 4), sn = 0; s && sn < 64 && Readable(s, 44); s = U32(s + 40), ++sn) {
          RenumberExpr(s + 4, old_number, number);
          const std::string_view action = Str(U32(s + 28));
          if (action.empty()) continue;
          std::string a = ReplaceAll(std::string(action), "ui_highlight " + std::to_string(old_number),
                                     "ui_highlight " + std::to_string(number));
          a = ReplaceAll(a, "\"" + old_name + "\"", "\"" + name + "\"");
          a = SetHint(a, row.hint);
          if (a != action) W32(s + 28, Intern(a));
        }
      }
      if (U32(it + 176) == kItemMulti) {
        Row r2{"", row.dvar, row.choices};
        PatchRow(it, r2);
      }
    }
  }
  // Move the two original rows up.
  for (uint32_t k = 0; k < 6; ++k) ShiftItem(U32(items + 4 * (row1 + k)), row_dy(0, y1));
  for (uint32_t k = 0; k < 6; ++k) ShiftItem(U32(items + 4 * (row2 + k)), row_dy(1, y2));
  std::vector<uint32_t> out;
  for (uint32_t i = 0; i < row2 + 6; ++i) out.push_back(U32(items + 4 * i));
  out.insert(out.end(), clones.begin(), clones.end());
  for (uint32_t i = row2 + 6; i < count; ++i) out.push_back(U32(items + 4 * i));
  const uint32_t array = REX_KERNEL_MEMORY()->SystemHeapAlloc(uint32_t(4 * out.size()));
  if (!array) return;
  for (size_t i = 0; i < out.size(); ++i) W32(array + 4 * uint32_t(i), out[i]);
  W32(menu + 416, array);
  W32(menu + 188, uint32_t(out.size()));
  REXLOG_INFO("bo1zm: PC PORT SETTINGS page: {} rows ({} items)", total_rows, out.size());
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
    if (auto it = saved.find("bo1zm_god"); it != saved.end())
      rex::cvar::SetFlagByName("bo1zm_god", it->second == "1" ? "true" : "false");
  }
  const std::string preset = REXCVAR_GET(bo1zm_graphics_preset);
  const std::string god = REXCVAR_GET(bo1zm_god) ? "1" : "0";
  std::string value;
  if (!DvarString("bo1zm_one", &value)) bo1zm::QueueCommand("set bo1zm_one 1");
  // Graphics
  if (!DvarString("bo1zm_graphics", &value)) {
    bo1zm::QueueCommand("set bo1zm_graphics " + preset);
  } else if (value != preset && !value.empty()) {
    rex::cvar::SetFlagByName("bo1zm_graphics_preset", value);
    saved["bo1zm_graphics"] = value;
    SaveSettings(saved);
    REXLOG_INFO("bo1zm: graphics preset {} (menu)", value);
  }
  // God mode
  if (!DvarString("bo1zm_god", &value)) {
    bo1zm::QueueCommand("set bo1zm_god " + god);
  } else if (value != god && !value.empty()) {
    rex::cvar::SetFlagByName("bo1zm_god", value == "1" ? "true" : "false");
    saved["bo1zm_god"] = value == "1" ? "1" : "0";
    SaveSettings(saved);
    REXLOG_INFO("bo1zm: god mode {} (menu)", value == "1" ? "on" : "off");
  }
  // Cheats: the port dvar's value is the game dvar's. A value other than the default is kept set (maps reset some
  // of these when they load); going back to the default sets it once.
  struct Cheat {
    const char* port;
    const char* game;
    const char* def;
  };
  static const Cheat kCheats[] = {
      {"bo1zm_ammo", nullptr, "0"},  // read by the patched player script (bo1zm_script_patch.cpp)
      {"bo1zm_fov", "cg_fov", "65"},
      {"bo1zm_speed", "g_speed", "190"},          {"bo1zm_jump", "jump_height", "39"},
      {"bo1zm_sprint", "player_sprintUnlimited", "0"}, {"bo1zm_thirdperson", "cg_thirdPerson", "0"},
  };
  // Only in a match: the front end is a level too, and its main menu is drawn on a TV in the 3D scene (third person
  // put the camera behind the player and hid the menu). In the front end the game's defaults are put back.
  std::string map;
  const bool in_match = DvarString("mapname", &map) && !map.empty() && map != "frontend";
  static std::map<std::string, std::string> seen;     // port dvar -> value last seen (for saving)
  static std::map<std::string, std::string> applied;  // port dvar -> value last applied to the game dvar
  for (const Cheat& c : kCheats) {
    if (!DvarString(c.port, &value)) {
      auto it = saved.find(c.port);
      bo1zm::QueueCommand(std::string("set ") + c.port + " " + (it != saved.end() ? it->second : c.def));
      continue;
    }
    if (value.empty()) continue;
    std::string& last_seen = seen[c.port];
    if (value != last_seen) {
      if (!last_seen.empty()) REXLOG_INFO("bo1zm: {} = {} (menu)", c.port, value);
      last_seen = value;
      if (saved[c.port] != value) {
        saved[c.port] = value;
        SaveSettings(saved);
      }
    }
    if (!c.game) continue;
    const std::string wanted = in_match ? value : std::string(c.def);
    std::string& last = applied[c.port];
    double current = 0;
    const bool registered = bo1zm::DvarNumber(c.game, &current);
    if (registered && (wanted != c.def || wanted != last) && std::fabs(current - std::atof(wanted.c_str())) > 1e-4)
      bo1zm::QueueCommand(std::string("set ") + c.game + " " + wanted);
    if (registered) last = wanted;
  }
}

}  // namespace

namespace bo1zm {
void MenusTick(uint8_t* base) {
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
  for (const uint32_t menu : FindMenus("options_3d")) ExpandPage(menu);
  PatchMenu("options", kOptionsRows, false);
  // In a match (pause menu > Options): the hidden 3D crosshair row becomes GOD MODE.
  PatchMenu("ingameoptions", kRows, true);
  PatchMenu("ingameoptions_splitscreen", kRows, true);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  if (ms > 10.0) REXLOG_WARN("bo1zm: menu pass took {:.1f} ms ({} regions)", ms, g_committed.size());
}
}  // namespace bo1zm
