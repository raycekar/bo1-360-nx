// Script text patches. BO1 keeps its GSC/CSC scripts as plain text and compiles them at load:
// Scr_AddSourceBuffer (TU11 sub_824267F0: r3 script instance, r4 name, r5 file name, r7 archive flag) returns a
// heap copy of the source (from the zone's rawfile, or the saved archive), and the compiler reads it after this
// call. The hook calls the original, then edits that buffer in place. Patches keep the length the same (padded
// with spaces), so line numbers and offsets do not move.
//
// Patches (each behind a setting):
//   bo1zm_splitscreen_fog = false: maps/_utility::set_splitscreen_fog() returns at once, so split screen keeps the
//   map's own fog and draw distance (the 360 pulled the fog in to 350..2986 units and culled at 10000 to save GPU).
//   bo1zm_max_clients > 4: start points and starting score for players past the 4th.

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>

#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>

REXCVAR_DEFINE_BOOL(bo1zm_splitscreen_fog, true, "BO1",
                    "Zombies split screen: keep the Xbox 360's closer fog and cull distance. false = full view distance.");

REXCVAR_DEFINE_BOOL(bo1zm_god, false, "BO1 cheats",
                    "God mode: players take no damage (also on the in-game PC PORT SETTINGS page)");

extern "C" int32_t bo1zm_party_slot_count;  // bo1zm_party_widen.cpp

namespace {

constexpr size_t kMaxScript = 8u << 20;

std::string_view GuestString(uint8_t* base, uint32_t ptr) {
  if (!ptr) return {};
  const char* s = reinterpret_cast<const char*>(base + ptr);
  return std::string_view(s, strnlen(s, kMaxScript));
}

// Replace `from` with `to` (same length or shorter, padded with spaces) at the first match at or after `start`,
// within `window` bytes of it. Returns true when patched.
bool PatchAfter(char* text, size_t len, size_t start, size_t window, std::string_view from, std::string_view to) {
  if (to.size() > from.size() || start >= len) return false;
  std::string_view hay(text + start, std::min(window, len - start));
  const size_t at = hay.find(from);
  if (at == std::string_view::npos) return false;
  char* p = text + start + at;
  std::memcpy(p, to.data(), to.size());
  std::memset(p + to.size(), ' ', from.size() - to.size());
  return true;
}

// Removes the spaces a C-like statement does not need (next to ( ) , ; = ! and at line starts), outside string
// literals, keeping every newline. Returns the shorter text.
std::string Compact(std::string_view in) {
  auto tight = [](char c) { return c == '(' || c == ')' || c == ',' || c == ';' || c == '=' || c == '!'; };
  std::string out;
  out.reserve(in.size());
  bool quoted = false;
  for (size_t i = 0; i < in.size(); ++i) {
    const char c = in[i];
    if (c == '"' && (i == 0 || in[i - 1] != '\\')) quoted = !quoted;
    if (!quoted && (c == ' ' || c == '\t')) {
      const char prev = out.empty() ? '\n' : out.back();
      const char next = i + 1 < in.size() ? in[i + 1] : '\n';
      if (prev == '\n' || prev == '\r' || prev == ' ' || tight(prev) || tight(next) || next == ' ' || next == '\t' ||
          next == '\r' || next == '\n')
        continue;
    }
    out += c;
  }
  return out;
}

// Inserts `code` at `at`; the room comes from tightening the spacing of the following lines (up to ~1200 bytes,
// whole lines, same length and line count, so later offsets and line numbers do not move).
bool InsertCompacting(char* text, size_t len, size_t at, std::string_view code) {
  std::string_view all(text, len);
  size_t end = at;
  std::string patched;
  for (size_t window : {1200u, 2400u, 4000u, 12000u, 24000u}) {  // the smallest stretch that makes room
    end = std::min(len, at + window);
    while (end > at && text[end - 1] != '\n') --end;
    if (end <= at) return false;
    patched = std::string(code) + Compact(all.substr(at, end - at));
    if (patched.size() <= end - at) break;
  }
  if (patched.size() > end - at) {
    REXLOG_WARN("bo1zm: script insert needs {} bytes, tightening {} bytes freed {}: \"{}\"", code.size(), end - at,
                end - at - (patched.size() - code.size()), std::string(all.substr(at, std::min<size_t>(160, end - at))));
    return false;
  }
  const size_t last_nl = patched.find_last_of('\n');  // pad before the last newline
  patched.insert(last_nl == std::string::npos ? patched.size() : last_nl, (end - at) - patched.size(), ' ');
  std::memcpy(text + at, patched.data(), patched.size());
  return true;
}

// God mode (dvar bo1zm_god, switched live from the PC PORT SETTINGS page): maps/_zombiemode::player_damage_override
// gets "if(GetDvarInt(#"bo1zm_god"))return 0;" as its first statement, so players take no damage while the dvar is 1
// (zombies, falls, explosions, their own grenades).
void PatchGodMode(char* text, size_t len) {
  std::string_view all(text, len);
  const size_t def = all.find("\nplayer_damage_override(");
  if (def == std::string_view::npos) return;
  const size_t brace = all.find('{', def);
  if (brace == std::string_view::npos || brace - def > 400) return;
  if (InsertCompacting(text, len, brace + 1, "if(GetDvarInt(#\"bo1zm_god\"))return 0;"))
    REXLOG_INFO("bo1zm: god mode check added to player_damage_override (dvar bo1zm_god)");
  else
    REXLOG_WARN("bo1zm: no room in player_damage_override for the god mode check");
}

// Infinite ammo (dvar bo1zm_ammo): player_monitor_travel_dist runs for every player and wakes every 0.1 s; while the
// dvar is 1 it also fills the clip of the weapon in hand (the engine's player_sustainAmmo does not stop the clip from
// emptying in Zombies).
void PatchInfiniteAmmo(char* text, size_t len) {
  std::string_view all(text, len);
  const size_t def = all.find("\nplayer_monitor_travel_dist(");
  if (def == std::string_view::npos) return;
  const size_t wait = all.find("wait .1;", def);
  if (wait == std::string_view::npos || wait - def > 300) {
    REXLOG_WARN("bo1zm: player_monitor_travel_dist found but not its wait; infinite ammo not added");
    return;
  }
  constexpr std::string_view kCode =
      "if(GetDvarInt(#\"bo1zm_ammo\")){w=self GetCurrentWeapon();if(w!=\"none\")self SetWeaponAmmoClip(w,"
      "WeaponClipSize(w));}";
  if (InsertCompacting(text, len, wait + 8, kCode))
    REXLOG_INFO("bo1zm: infinite ammo check added to player_monitor_travel_dist (dvar bo1zm_ammo)");
  else
    REXLOG_WARN("bo1zm: no room in player_monitor_travel_dist for the infinite ammo check");
}

// More than 4 players: maps have 4 start points (on some in separate rooms). Fills the script array `structs` up to 18:
// each other player starts up to 48 units from one of the map's points; of 8 directions, the one that ends farthest from
// all points so far, as far as a player can move there and with a floor below.
constexpr std::string_view kMoreStartPoints =
    "for(i=structs.size;i>3&&i<18;i++){b=structs[i%4];s=SpawnStruct();s.angles=b.angles;s.origin=b.origin;"
    "s.script_noteworthy=b.script_noteworthy;m=0;o=b.origin+(0,0,16);for(j=0;j<8;j++){"
    "e=PlayerPhysicsTrace(o,o+AnglesToForward((0,j*45,0))*48);g=PlayerPhysicsTrace(e,e-(0,0,80));"
    "if(g[2]<e[2]-75)continue;n=999;for(k=0;k<i;k++){d=Distance(e,structs[k].origin);if(d<n)n=d;}"
    "if(n>m){m=n;s.origin=g;}}structs[i]=s;}";

// Verruckt has two sides with 4 points each and puts players 1 and 2 on one, all others on the other: with this, 5 and 6
// go with 1 and 2, 7 and 8 with 3 and 4, and so on. (Its points are filled up in PatchMorePlayers.)
void PatchVerrucktSides(char* text, size_t len) {
  std::string_view all(text, len);
  const size_t def = all.find("\nspawn_point_override()");
  size_t split = std::string_view::npos;
  if (def != std::string_view::npos)
    for (std::string_view test : {"i<2", "i < 2"}) split = std::min(split, all.find(test, def));
  if (split != std::string_view::npos && split - def < 2000 && InsertCompacting(text, len, split + 1, "%4"))
    REXLOG_INFO("bo1zm: Verruckt: more than 4 players split between both sides");
  else
    REXLOG_WARN("bo1zm: Verruckt: more than 4 players not split between both sides");
}

// Fills up the lists all maps take their start points from, before the map's (or the shared) function places the
// players; also the 500 points the score table has for 1 to 4 players instead of its fallback, 3000.
void PatchMorePlayers(char* text, size_t len) {
  std::string_view all(text, len);
  size_t at = all.find("[[level.Player_Spawn_func]]");
  if (at != std::string_view::npos) at = all.rfind('\n', at);
  const std::string code =
      "for(q=0;q<3;q++){y=\"targetname\";z=\"initial_spawn_points\";if(q){y=\"script_noteworthy\";z=\"north_spawn\";}"
      "if(q>1)z=\"south_spawn\";structs=getstructarray(z,y);" + std::string(kMoreStartPoints) +
      "if(structs.size>4)level.struct_class_names[y][z]=structs;}";
  if (at != std::string_view::npos && InsertCompacting(text, len, at + 1, code))
    REXLOG_INFO("bo1zm: start points for more than 4 players added");
  else
    REXLOG_WARN("bo1zm: start points for more than 4 players not added");
  int scores = 0;
  constexpr std::string_view kScore = "\"zombie_score_start_\"+players.size+\"p\"";
  for (size_t p = all.find(kScore); p != std::string_view::npos; p = all.find(kScore, p + 1))
    scores += PatchAfter(text, len, p, 60, "3000", "500");
  REXLOG_INFO("bo1zm: starting score for more than 4 players set in {} places", scores);
}

void PatchSplitscreenFog(char* text, size_t len) {
  std::string_view all(text, len);
  const size_t def = all.find("\nset_splitscreen_fog(");
  if (def == std::string_view::npos) return;
  if (PatchAfter(text, len, def, 400, "!IsSplitScreen()", "1"))
    REXLOG_INFO("bo1zm: split-screen fog off (maps/_utility set_splitscreen_fog returns at once)");
  else
    REXLOG_WARN("bo1zm: set_splitscreen_fog found but its guard was not; split-screen fog stays on");
}

}  // namespace

REX_EXTERN(__imp__sub_824267F0);
REX_HOOK_RAW(sub_824267F0) {  // Scr_AddSourceBuffer
  const std::string name(GuestString(base, ctx.r4.u32));
  __imp__sub_824267F0(ctx, base);
  const uint32_t buf = ctx.r3.u32;
  if (!buf) return;
  char* text = reinterpret_cast<char*>(base + buf);
  const size_t len = strnlen(text, kMaxScript);

  if (!REXCVAR_GET(bo1zm_splitscreen_fog) && (name == "maps/_utility" || name == "maps\\_utility"))
    PatchSplitscreenFog(text, len);
  if (name == "maps/_zombiemode" || name == "maps\\_zombiemode") {
    PatchGodMode(text, len);
    PatchInfiniteAmmo(text, len);
    if (bo1zm_party_slot_count > 4) PatchMorePlayers(text, len);
  }
  if (bo1zm_party_slot_count > 4 && (name == "maps/zombie_cod5_asylum" || name == "maps\\zombie_cod5_asylum"))
    PatchVerrucktSides(text, len);
}
