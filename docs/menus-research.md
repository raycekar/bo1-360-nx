# In-game menu pages for the port

Goal (user's choice): the port's settings inside BO1's own menus, as bo2-360-nx does in BO2's Lua menus.

## What is in place (zm, `zm/src/bo1zm_menus.cpp`)

- **Main menu > Options > PC PORT SETTINGS**: the Options row that was STEREOSCOPIC 3D SETTINGS opens the page that
  was `options_3d`, rewritten with one row: GRAPHICS (LOWEST / LOW / XBOX 360 / HIGH / ULTRA, dvar `bo1zm_graphics` ->
  `bo1zm_graphics_preset`). Kept in `bo1zm_menu.txt` beside the exe for the next start.
- **In a match: pause menu > Options > PC PORT SETTINGS** opens the in-match page with 8 rows: GRAPHICS (the same,
  kept) and the cheats, which are per game, for all players, not saved, and off at the start of every match (god mode
  starts at the `bo1zm_god` setting, false by default; a level restart on the same map keeps them):
  - GOD MODE (`bo1zm_god`: `maps/_zombiemode::player_damage_override` starts with
    `if(GetDvarInt(#"bo1zm_god"))return 0;`)
  - INFINITE AMMO (`bo1zm_ammo`: the patched `player_monitor_travel_dist` refills the clip every 0.1 s; the engine's
    `player_sustainAmmo` does not stop the clip from emptying in Zombies)
  - FIELD OF VIEW 65 / 75 / 80 / 90 / 100 (`cg_fov`), MOVE SPEED normal 190 / 250 / 320 (`g_speed`), JUMP HEIGHT
    normal 39 / 80 / 200 (`jump_height`), UNLIMITED SPRINT (`player_sprintUnlimited`), THIRD PERSON (`cg_thirdPerson`).
    Applied only in a match (`mapname` not `frontend`: the front end is a level whose main menu is drawn on a TV in
    the 3D scene, and third person hid it); values other than the default are kept set (maps reset some of them).
- Where the in-match entry and page come from:
  - The in-match Options (`ingameoptions`, one menu for single player and split screen, two layouts) has a hidden 3D
    crosshair row at the end of the single-player layout: it becomes PC PORT SETTINGS (blank choice on `bo1zm_one`,
    actionOnEnterPressOnly = 1 so A runs its action `open ingame_difficulty`). Split screen hides that row (and SELECT
    SAVE DEVICE), so in a split-screen match (`splitscreen_playerCount` > 1) the BRIGHTNESS button row that ends the
    split layout is cloned one row lower as PC PORT SETTINGS.
  - The page is `ingame_difficulty` (Campaign's lower-difficulty popup, loaded in every match, unused in Zombies):
    its box is enlarged, its text and buttons taken out, its B script changed from "close self ; open pausedmenu" to
    "close self" (back to Options), and 8 rows cloned from the Options' PLAYER NAME INDICATOR row (shown in both
    layouts, unlike the 3D row) are put in.
  - In a match the UI uses the menus straight from the zone (no live heap copy); `rectClient` is relative to the
    menu's rect (the UI sets rect = menu rect + rectClient when the menu opens), and the Options rows are aligned to
    the left edge of the 640x480 virtual screen (horzAlign 1) while the popup is centred (2).
- Script patches that need room: `Compact()` in `bo1zm_script_patch.cpp` (below).
- Test pipe: `cmd openmenu options_3d` opens the main-menu page (from the main menu, once it has focus).
  `tools/win/menu_probe.py` lists the pool (`scan '*'`), a menu's items (`items <name|address>`), one item in depth
  (`item <address>`) and a menu's own scripts (`menu <address>`).
- Not done: the focused row of the in-match page has no white bar (the arrows show it); Multiplayer (`bo1mp`).

## How BO1 (360, TU11) keeps its menus

- Menus are compiled assets (menuDef / itemDef; event handlers are text scripts) in `frontend.zone` and the UI zones
  of a match (`patch_ui.zone`, ...). There is no .menu text to patch at load as with GSC.
- menuDef_t slots live in a fixed pool in the exe's data (424 bytes each; one slot at 8288CF68). Free slots hold a
  pointer to the next free slot. `open <name>` finds menus through the asset table (16-byte entries, type 0x17 =
  menu).
- **Two copies** of a loaded menu sit in the pool: the asset (items in the zone, A2.../B00...) and a live copy the UI
  builds from it (items in the UI heap, B38...; the items' `parent` points at the live copy). The UI draws the live
  copy; the port patches both.

### Layouts (360 differs from the PC structs in OpenAssetTools' T5_Assets.h: per-client arrays have 4 entries)

| Struct | Size | Fields (offset) |
|---|---|---|
| windowDef_t | 176 | name 0, rect 4 (x, y, w, h, horz, vert), rectClient 28, group 52, style 56, borderSize 76, staticFlags 80, dynamicFlags[4] 84, nextTime 100, foreColor 104, backColor 120, borderColor 136, outlineColor 152, rotation 168, background 172 |
| menuDef_t | 424 | window 0, font 176, fullScreen 180, ui3dWindowId 184, itemCount 188, fontIndex 192, cursorItem[4] 196, fadeCycle 212, priority 216, fadeClamp 220, ..., onEvent 292, onKey 296, visibleExp 300, showBits 320, hideBits 328, allowedBinding 336, soundName 340, focusColor 352, disableColor 368, rectXExp 384, rectYExp 400, items 416 |
| itemDef_s | 280 | window 0, type 176, dataType 180, imageTrack 184, dvar 188, dvarTest 192, enableDvar 196, dvarFlags 200, typeData 204, parent 208, rectExpData 212, visibleExp 216, showBits 232, hideBits 240, forecolorAExp 248, ui3dWindowId 264, onEvent 268, animInfo 272 |
| textDef_s | 140 | textRect[4] 0, alignment 96, fontEnum 100, itemFlags 104, textAlignMode 108, textalignx 112, textaligny 116, textscale 120, textStyle 124, text 128, textExp 132, textTypeData 136 |
| focusItemDef_s | 8 | onKey 0, multiDef* 4 (the multiDef follows inline) |
| multiDef_s | 396 | dvarList[32] 0 (labels), dvarStr[32] 128 (values), dvarValue[32] 256, count 384, actionOnEnterPressOnly 388, strDef 392 |
| ExpressionStatement | 16 | filename 0, line 4, numRpn 8, rpn 12; rpn entry 12 bytes {type (0 constant, 1 command, 3 end), dataType (0 int, 1 float, 2 string), value} |
| GenericEventHandler | 12 | name 0 ("action", "onFocus", "leaveFocus", ...), script 4, next 8 |
| GenericEventScript | 44 | prerequisites 0, condition 4 (ExpressionStatement), type 20, fireOnTrue 24, action 28 (text), blockID 32, constructID 36, next 40 |

Item types: 1 text, 2 image, 3 button, 10 multi (choice row). A row in these menus is ~6 items: two backgrounds, the
"select" prompt, the label (text expression with one string constant, plus a highlighted copy shown when
`localVarInt(ui_highlight)` equals the row's number) and the multi item.

### What a row rewrite touches

- Label: the string constant in the label items' text expressions (`@MENU_STEREO_3D_CAPS` -> "GRAPHICS").
- Choices: the multi item's dvar (+188) and its multiDef (labels, values, count, strDef = 1 for string values,
  actionOnEnterPressOnly = 0 so A edits the value in place: with 1, A ran the row's action instead).
- Hint line: the onFocus script's `execNow set ui_hint_text "@KEY"` (a new action string).
- Visibility: rows tied to 3D test `dvarbool(r_stereo3DOn)` / `r_stereo3DAvailable` in their visible expressions and
  script conditions; on the port's pages those constants read `bo1zm_one` (a dvar set to 1).
- The 3D row's action opened the `options_3d_on/off` confirmation popups: removed.

## Cloning rows (`CloneRow`)

In the live copy the UI keeps each row's 6 items and everything they point to (textDef, expressions and their RPN
arrays, event handlers, scripts and their action text, focusItemDef + multiDef, UIAnimInfo and its animation states)
in one contiguous block, in item order. A row is cloned by copying GOD MODE's block (from its first item to the next
row's first item) and adding the copy's offset to every word that points inside the block. Then, per clone:

- item name (the multi item's name, e.g. `options_3d_OPTION_POSITION_TWO`; the highlight animations
  `execnow ui_animate options_3d "<name>" highlightOn/Off` find items by it) -> `options_3d_PORT_<n>`, in the items
  and in the action text;
- highlight number: `setLocalVarInt ui_highlight 15` in the actions and the int constant 15 in the visible
  expressions (`localVarInt(ui_highlight) == 15` shows the black-on-white label) -> 16, 17, ...;
- label constant, multi dvar and choices, hint;
- position: rect y (+8), rectClient y (+32) and every animation state's rectClient y (animParamsDef_t 108 bytes,
  rectClient at +4; UIAnimInfo: count +0, states** +4, current +8, next +116): the Default / highlightOn /
  highlightOff / disabled states hold absolute rects.

The original two rows move up the same way, and the menu gets a new item array (rows top to bottom, then the page's
other items: navigation follows array order) and itemCount 63. Only the live copy is expanded (its items' parent is
itself); a zone reload rebuilds it and the expansion runs again.

## Script patches with no spare room

Same-length GSC patches get their room from `Compact()`: spaces next to ( ) , ; = ! and indentation are removed
outside string literals, newlines kept, the stretch padded with spaces before its last newline (1.2 KB, or up to 4 KB
when the code is tight).

## Next

- Multiplayer (`bo1mp`): same approach on its options menus.
