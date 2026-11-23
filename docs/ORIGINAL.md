# How the original DFPlex (DF 0.47.04) works

Reference notes from reading `original/dfplex` (white-rabbit, v0.2.1). File refs are
relative to that checkout.

## Multiplexing = rebuild by input replay (no memory snapshots)

Each frame, for each player (`dfplex_update`, server/dfplex.cpp:678-837):

1. `return_to_root()` (hackutil.cpp:127): `Gui::resetDwarfmodeView()`, then feed
   SELECT/LEAVESCREEN up to 300 times; dismissed screens are unlinked and deleted.
2. `restore_data` (state.cpp:205): write back a handful of globals field by field
   (menu width, designation marker/priority, follow_unit/item).
3. Replay the player's recorded `RestoreKey` stack through `vs->feed(&keys)`
   (state.cpp:387). After each key, verify the menu id (`get_current_menu_id()`,
   a focus string + many suffixes) and depth match what was recorded; on mismatch
   truncate the stack (player gets bounced up a level).
4. Per-key callbacks restore extra state (selected unit via UNITVIEW_NEXT loops,
   squad selections by id, stockpile `custom_settings`, cursor).
5. `restore_cursor`, `restore_post_state` (building resize, kill targets...).
6. `SetPauseState(true); vs->logic(); SetPauseState(global_pause)`.
7. Apply this player's new queued keys; record those that change menu id/depth.
8. `capture_post_state` (state.cpp:607): read back view/cursor/selection/etc.
9. `grid_resize` to the player's size, `vs->render()`, read every cell with
   `Screen::readTile` into a screen buffer, diff against the player's last
   buffer, restore host size, `return_to_root()`.

Only `plugin_onupdate` is used (no vmethod interposes, no renderer hooks).
DF's own frame runs after `dfplex_update` returns, at root, host size, with pause
set from dfplex's `global_pause` -- menus never pause the game unless configured.

## Input

Browser sends `[111, keyCode, charCode, mods]`. DFPlex re-implements DF's key
binding table (`keymap.cpp` parses `data/init/interface.txt`) to map to a
`std::set<df::interface_key>` and calls `vs->feed()` directly. No SDL events.

## Transport

websocketpp (Boost.Asio) on PORT 1234; cpp-httplib serves static/ on 8000.
Pull model: browser sends 110, server replies with changed tiles
(`[110, nclients, 1, load(4), dimx, dimy, len, info\0, dbglen(2), dbg, then 5 bytes/tile:
x, y, ch, bg|is_text<<6|is_overworld<<7, (fg+bold*8)&0xF]`). Curses glyphs only;
the browser draws CP437 from its own tileset PNGs. Browser caps at 20 fps.
Per-player grid size via `[117,w,h]` and `enabler->renderer->grid_resize`.

## Conflict handling

None up front. Players run sequentially within a frame against the one real game;
stale menus are detected at replay time (menu id mismatch / missing ids).
"Uniplex" mode (`\`) = everyone shares the single real UI; auto-enabled for
popups, non-root pushed screens, and outside fortress mode.

## Overlays drawn into each player's buffer

Status line (player count, PAUSED, SIEGE), chat log, other players' cursors ('X')
and selection rectangles, other players' construction plans.

## Config (data/init/dfplex.txt)

PORT, STATICPORT, MAX_CLIENTS, PAUSE (ALWAYS/EXPLICIT/DWARFMENU/ANYMENU),
CURSOR_IS_TEXT, PREV/NEXT_CLIENT_POS_KEY, DEBUGKEY, SERVERDEBUGKEY, MULTIPLEXKEY,
CHATKEY, CHAT_NAME_KEY, CHAT_NAME_REQUIRED, KEYSTACK_MAX. Env vars DFPLEX_*.
bans.txt (IP list). Lua API: client count/ids, get/set client cursor & view,
mutex lock, `register_cb_post_state_restore`.

## What does not survive into DF 50+

- Almost every 0.47 fortress viewscreen (`viewscreen_layer_militaryst`,
  `viewscreen_unitlistst`, ...) and `ui_sidebar_menus`, `ui_build_selector` are gone.
  The fortress UI is now one `viewscreen_dwarfmodest` plus `game->main_interface`.
- `ui` is now `plotinfo`.
- The UI is mouse-driven; replaying keystrokes cannot reach most menus.
- Graphics are texture-based (texpos layers), not CP437 glyphs.

Per white-rabbit (Bay12, 2024-06-05): "dfplex works by rapidly entering and exiting
menus (once per menu depth per player per frame) ... Multiplayer needs to be redone
entirely from scratch. Many of the same ideas might be applicable."
