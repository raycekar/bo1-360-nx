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
  PatchMenu("options", kOptionsRows, false);
  // In a match (pause menu > Options): the hidden 3D crosshair row becomes GOD MODE.
  PatchMenu("ingameoptions", kRows, true);
  PatchMenu("ingameoptions_splitscreen", kRows, true);
  const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
  if (ms > 10.0) REXLOG_WARN("bo1zm: menu pass took {:.1f} ms ({} regions)", ms, g_committed.size());
}
}  // namespace bo1zm
