# DFPlex for DF 53 -- design

Goal (same as the original DFPlex): every connected player gets their own *real* Dwarf
Fortress fortress-mode interface -- own camera, own open menus, own selections -- against
one shared simulation, played from a web browser. No re-implemented menus: players use
DF's own UI, so the port tracks DF's interface for free.

Target: Steam DF 53.17 linux64 + DFHack 53.17-r1. See ORIGINAL.md for how 0.47 DFPlex worked
and why its approach (rebuilding menus by replaying keystrokes every frame) cannot survive
the v50 interface rewrite.

## What changed in DF 50+ that makes a different approach possible

In 0.47 the UI state was spread across a stack of viewscreen objects that DFPlex had to
destroy and rebuild by replaying keys. In 53.x fortress mode is a single
`viewscreen_dwarfmodest`, and essentially all UI state -- which menus are open, every
sub-interface's selection, scroll and widget tree -- lives in **one struct,
`game->main_interface`** (48,272 bytes), plus a short list of other globals (camera,
cursor, selection rectangle, mouse state, focused textbox).

That makes **state snapshotting** feasible where 0.47 needed replay.

## Per-player UI state: in-place byte exchange

`main_interface` cannot be copied or moved naively. Measured with `dfplex scan` (output in
`docs/scan/`): 112 raw pointers, 195 vectors of pointers, 58 opaque members (28
`std::function`, 15 `shared_ptr<widget>`, `std::variant` tooltips, one `std::fstream`),
`std::map`/`std::set`/`unordered_map`s, and widgets whose children hold raw `parent`
pointers back to `&game->main_interface.<member>`. Many of these are self-referential.

Invariant: **a player's `main_interface` bytes are only ever live at the real address.**

- *Switch to player P*: byte-exchange the live struct with P's stash. Every pointer inside
  P's state (SSO buffers, map headers, widget parents, lambda captures) was created at the
  live address, so it is valid again the moment the bytes are back there. The stash is
  inert storage DF never sees.
- *Create player P*: stash the resident bytes, run **DF's own constructor** in place at the
  live address, take the fresh bytes as P's stash, put the resident bytes back. Nothing is
  ever copied from another player, so no heap object gets two owners.
- *Destroy player P*: swap P in, run **DF's own destructor** in place, put the resident back.

Measured (`dfplex probe-fresh`): DF's constructor builds widget trees lazily (`info`,
`settings`, `unit_selector` have 0 children until opened), so each player's trees are built
by DF itself the first time that player opens the menu -- separate ownership by construction.
DF's constructor leaves plain members uninitialized (the real `game` is in `.bss`, which
the loader zero-fills), so creation is **zero-fill + constructor**. DF then applies a few
startup defaults; measured with `dfplex probe-fresh FILE` (field diff vs the idle live
state, `docs/scan/diff-title.tsv`, `docs/scan/diff-fort.tsv`) they are 20-odd scalars
(`main_designation_selected=-1`, `bottom_mode_selected=-1`, `skill_*=true`, hover ids -1,
two widget flags, `-30000` coords) plus the hover-instruction help texts, which are deep
copied from the resident state. See `apply_startup_defaults()` in `src/uistate.cpp`.

**Verified in a live fort (2026-11-22, `dfplex hotseat`):** create a second state; host
opens Creatures, p2 opens Tasks and moves its camera; 5 round-trip swaps with frames
rendering in between keep each player's panel and camera intact; destroying a state that
had built widgets (DF's destructor) and recreating it works; no crashes.

Other per-player globals swapped alongside (plain values unless noted):
`window_x/y/z`, `cursor`, `selection_rect`, `gview->cur_textbox` (pointer into a widget
tree), `enabler` mouse fields (`mouse_lbut/rbut/mbut`, `*_down`, `*_lift`, `tracking_on`),
`enabler->last_text_input`, `gps->mouse_x/y`, `gps->precise_mouse_x/y`,
`plotinfo->follow_unit/follow_item`, `game->minimap` update flags. Shared, not swapped: the
map zoom and grid size (host's; per-player sizes are a later milestone, as in DFPlex's
`grid_resize`).

The map hover box ("oak", a dwarf's name) comes from the global `ui_look_list`, which DF
fills in `viewscreen_dwarfmodest::logic()`: with no big panel open and the mouse over the
map, it calls its look function (0x1679720) for the tile under the mouse when that tile
changes and every 500 ms, storing `main_interface.last_hover_m`/`last_hover_click_update`.
The render draws the box when `last_hover_m` is set and the list is not empty. `logic()`
only runs for the host, so each player has their own list (`src/hover.h`), swapped in for
their render pass, where dfplex applies the same rule with their mouse. The look function
also prepares `world.viewport` for the player's camera, so it is prepared again for the
host's after the passes. Verified: a pinned player hover over a dwarf shows "name,
profession / floor" in the player's frame only; the host's list stays empty.

Dangling game pointers: units/buildings/jobs/items referenced from a stashed state may be
freed while it is swapped out (DF only cleans the live copy). On swap-in, menus whose
target object no longer exists must be closed/cleared before DF touches them. Start with the
known ones (view_sheets unit/item/building, job_details, trade, stockpile cur_bld, civzone,
building/construction buttons) and grow the list.

### Finding DF's constructors (stripped binary)

`dwarfort` is a non-PIE, stripped ELF. `game` is at 0x272af40 (DFHack symbols.xml).
The static initializer at 0x538aab does `lea rbp,[game]; call 0x1334350` (gamest ctor) and
`__cxa_atexit(0x1328c50, &game)` (gamest dtor). Inside them:
`lea rdi,[this+0x78]; call 0x1331150` (main_interface ctor) and
`lea rdi,[this+0x78]; call 0x1326500` (main_interface dtor). `src/df_native.cpp` checks the
binary md5 and each function's first 16 bytes before use.

## Threads and where per-player work runs

DF 53 runs `mainloop()` (logic, input `feed`) and `render_things()` (fills `gps` buffers) on
a simulation thread; the main thread handles SDL events and draws the previous frame's
buffers (`renderer->display()`) concurrently with the next logic pass.

All multiplexing runs on the simulation thread, in two places:

```
plugin_onupdate (between DF frames, core lock held):
    for each remote player P with queued input:
        swap_in(P); repair stale refs
        apply P's input (mouse fields + feed(keys) on the fortress screen and its widgets)
        record P's focus string and cursor; swap_out(P)

viewscreen_dwarfmodest::render interpose (inside render_things, main thread blocked):
    for each remote player P due a frame (input since the last pass, or unthrottled):
        swap_in(P); clear gps; render(); widgets.render(); draw others' cursors + camera boxes
        copy gps buffers + viewport layers -> P's frame
        swap_out(P)
    DF then renders the host's own view as usual.
```

Input must not be fed inside `render_things`: DF silently ignores keys fed to the fortress
screen there (verified 2026-11-22 by feeding the *host's* own UI from the render hook --
before and after DF's render, no effect -- versus from `plugin_onupdate`, which works).
Milestone 3's tests passed with input fed in the render pass; why that stopped working
later was not pinned down.
Pause policy (from the original): one player's open menu must not pause everyone; dfplex
owns the pause flag and restores it after each player.

## Viewer: each remote player runs their own DF (decided 2026-11-22)

Remote players run their own copy of DF + DFHack + dfplex in **client mode**. The host
renders each player's view into DF's tile buffers and sends them; the client's DF draws
them with DF's own renderer -- pixel-identical to the real game, the player's own
keybindings, local sound possible, and no renderer to re-implement. Only the host needs
the binary-specific constructor addresses; the client only touches documented DFHack
structures.

Per frame, per remote player, the host captures every buffer the renderer reads (gps
interface layers + main viewport layers), XOR-deltas it against what that player last
received, deflates it, and sends it. The client inflates, un-XORs and writes the buffers
into its own gps from a full-screen DFHack screen; DF's renderer does the rest. Input goes
the other way as DF-level events (interface_key sets from the client's own keybindings,
mouse tile/pixel position and buttons, text input), which the host replays into that
player's swapped-in state.

Known catches: (1) a client sitting on its title screen has not loaded the host world's
graphics, so textures must be synced on connect (host sends the tile sheets the client is
missing; client registers them and translates texpos ids); (2) the client's grid and
viewport size must match what the host rendered -- first version requires matching window
size, per-player sizes later (the original did per-player `grid_resize`).

Transport: cpp-httplib 0.67 (vendored, MIT) WebSocket, so a browser viewer can reuse the
same protocol later.

Later idea (not scheduled): **zero-install browser viewer** -- same protocol, a JS port of
`g_src/renderer_2d.hpp`, so friends without DF can join from a link.

## Milestones

1. **Hotseat** -- per-player UI state create/swap/destroy in one DF window. DONE.
2. **Viewer link** -- `dfplex host` / `dfplex join`; host captures its own frame after DF
   renders it and streams it; client DF displays it (texture sync, buffer transfer);
   client input drives the host UI. DONE (2026-11-22): a saved frame replays on a client
   with 0 differing pixels (960,000 compared); live stream at ~30 fps with XOR-delta+zlib;
   lazy texture fetch (~1,000 tiles per screen); client keys and mouse clicks drive the
   host UI.
3. **Per-player views** -- each connected client gets its own UI state; host renders one
   extra pass per player in the render hook and streams each player their own frame. DONE
   (2026-11-22): `viewscreen_dwarfmodest::render` interpose (priority 200, outside DFHack's
   overlay so players get overlays too) swaps each player's UI state in, replays their input,
   renders, captures, swaps back, restoring the host's mouse and zoom. Verified: host on
   Creatures/Work orders while the client independently opens Tasks/Places, moves its camera,
   goes down a z-level and designates digging (6 tiles appear in the shared world); per-player
   minimap (captured during the player's pass); per-player DFHack overlays; stale pointers
   repaired on swap-in (client's stockpile panel closes cleanly when the host deletes the
   stockpile); 20 s with the game running: host 100 fps / 49 gfps, client ~30 captures/s,
   only changed frames sent.
   Needs DFHack's `Gui::clearFocusStringCache`. Stock DFHack 53.17-r1 does not export it
   (`patches/dfhack-export-clearFocusStringCache.patch`, DFHack PR #6054), but its Linux
   `libdfhack.so` keeps a full symbol table with the function as a local symbol: dfplex finds
   it there (dladdr on a DFHack export for the load base, then `.symtab`). Without it,
   DFHack's per-viewscreen focus-string cache answers for whoever looked first in that tick:
   overlay widgets render for the wrong participant's menus and throw (orders.lua,
   sort.lua...), and one error aborts every overlay of that frame, so they flicker.
   Verified (2026-12-05) with clearing off: a client on the map showed the host's work-order
   overlay in 24 of 30 frames; with the `.symtab` lookup (same address as the export), 0 of
   30, and a client on work orders kept its own in 30 of 30.
4. **Hardening** -- in progress.
   DONE (2026-11-22):
   - client matches the host's window size and zoom automatically on join (resizes its own
     window -- SDL resize + synthetic SDL_WINDOWEVENT_RESIZED, the only event DF reacts to --
     and sets the zoom the way DF does) and restores its own on leave; mismatched interface
     scale is explained instead. 19 join/leave cycles with resizing, clean.
   - `dfhack-config/dfplex.json`: port, bind, password, max_players, host_name (the name
     players see for the host; reserved for joining, as is "host"); hello carries a password
     (protocol v2); wrong/missing password and full server are refused with a reason.
   - presence: every participant's cursor drawn as a colored marker + name on everyone else's
     map (and in the host's window).
   - idle players (game paused, no input, unchanged frames) are re-rendered 2x/s instead of
     ~30x/s.
   - client never calls cpp-httplib from DF's threads (its thread_local random_device for
     WebSocket masking would pin the plugin in memory, making hot reload keep old code).
   - other participants' camera boxes drawn on everyone's minimap in their color (and on the
     host's), next to DF's own box.
   - player input applied from `plugin_onupdate` instead of the render pass (see Threads).
   - frame protocol v3: platform-independent wire widths. DF's `long` interface arrays
     (8 bytes on Linux, 4 on Windows) travel as int32, so Linux and Windows peers interoperate.
   - Windows build: `tools/build-win64` cross-builds DFHack + dfplex with DFHack's MSVC
     docker image (output in `dfhack/build/win64-cross/output`; a Wine `cl.exe` can hang at
     0% CPU -- stop the container and rerun, the build resumes). Verified 2026-11-22: builds
     and links (`dfplex.plug.dll`, imports only dfhack/CRT/WS2_32; zlib static), exports the
     standard plugin entry points; DFHack's loader only requires matching ABI and version
     string, so the DLL alone drops into a stock Steam DFHack 53.17-r1
     (`dist/dfplex-win64-53.17-r1.zip`). Not yet run on Windows. On Windows dfplex can join;
     hosting player UIs needs the Windows addresses of `main_interface`'s
     constructor/destructor (not done).
   - gps texture constant tables on Windows (2026-12-05): `tools/gen_gps_layout.sh` also
     compiles `g_src/graphics.h` with MSVC (`cl.exe` in DFHack's build container, `/DWIN32`
     as DF's Windows build) and writes both layouts into `gen/gps_layout.h`. graphicst is
     308744 bytes there (309568 on Linux); 91 tables sit 824 bytes earlier, 2 sit 828
     earlier. Before this, Windows clients skipped the tables, so shallow water (levels 1-6,
     `underwater_*_texpos`), floor edges and shadows were missing or wrong for them. Both
     layouts list the same tables in the same order (static_assert), since the host sends
     values in its order and the client writes them with its own offsets.
   - event logs (`dfplex HH:MM:SS ...` lines in stderr.log): host logs connections, refusals
     with reason (client protocol/texture base on mismatch), joins, UI-state creation and
     departures (cause, duration, traffic); client logs each connection step, window/zoom
     matching and on-screen messages, flushed per line so a crash leaves its last step.
   - Windows crash mapping: the Windows dfplex is built with `/Z7` + `/DEBUG /MAP` (`/Zi`
     fails under Wine, C1902); each shipped DLL is archived with its PDB and map in
     `dist/symbols/<build>/`, and `tools/winsym OFFSET` turns an Event Viewer "Fault offset"
     into the dfplex function.
   - players can't reach DF's options menu (Esc at the top level sends LEAVESCREEN *and*
     OPTIONS; or the gear button): its Save / Save and quit / Retire / Abandon act on the
     host's game and its Settings / Key bindings are the host's. A player's "quit" shut the
     host down (2026-11-22). The host closes the menu right after the input that opened it
     (only the help guide is allowed) and sends S_NOTICE; the client shows "Enter: leave the
     game, Esc: stay" -- so Esc at the top level is now the natural way out.
   - the `dfplex` command's hotkey guard is `Gui::anywhere_hotkey`: DFHack's default allows
     plugin hotkeys only with a world loaded, so Ctrl-Shift-L never fired on a client that
     joined from the title screen (a Windows tester had to force-close DF).
   - per-player display toggles DF keeps in global settings: SHOW_RAMP_ARROWS (key r) is part
     of each player's swapped view globals.
   - per-player window size and zoom (2026-11-23). A client reports its window (C_LAYOUT:
     grid, pixels, interface tile size) to a host advertising F_LAYOUT in S_WELCOME; the host
     gives that player a screenset::Set -- their own gps interface/top layers, 9 viewports
     (also replaced in gps->viewport), dims, clipping, init.display.grid, pixel/tile sizes,
     zoom, force_full_display_count and top_in_use -- allocated like gps_allocate() and
     set_dims_and_allocate(), and swapped into gps alongside their UI state. DF and DFHack then
     lay out every panel for that player's window (verified: clicks at rows that exist only in
     the player's taller window work; DF popups placed for their width). Details:
     - Swapping gps outside render_things races DF's main thread, which displays frames
       concurrently with logic and reads gps -- after every render command, even ones where
       the simulation thread did not render (ENABLERFLAG_RENDER unset). The display is fenced
       with a mutex: vmethod hooks on renderer_2d take it in tidy_tile_cache() (do_frame calls
       it right before display()) and release it in render() (the present right after);
       plugin_onupdate holds it (try_lock_for 25 ms) while feeding input to players with sets,
       and skips while a viewport reshape is pending (only the simulation thread requests
       those). Rejected on the way: main-thread CoreSuspender (DFHack asserts against it);
       parking the main thread in a render callback (the frame-capped simulation thread then
       waits for the main thread); counting renders vs presents (missed displays without a
       render: with two players the host displayed a player's buffers once -- garbled UI,
       black map until a full redraw). Input latency ~0.1-0.2 s. A host window resize in that
       window is detected (Set::hijacked) and recovered from.
     - Zoom keys of a player with a set are handled by dfplex (DF's 64..256, step 32); DF's own
       handler would flag the host's viewports for reshaping.
     - DF repaints every interface element each frame but erases last frame's from memory in
       the shared fortress screen, so each player frame starts from a cleared interface.
     - DFHack overlay widgets are re-laid-out for the player's size around their pass (Lua, as
       reposition_widgets() but without its full-redraw request).
     - minimap.mustmake makes DF redraw the whole screen; it was set on every UI swap (full
       redraws every frame for host and players). Now only when the z-level differs.
     - Clients without F_LAYOUT support (or hosts without it) keep the old behaviour: the client
       resizes its window to the host's.
   - verified 2026-11-23 with two clients at once (1440x900 and 1280x720, zooms 160 and 224,
     host 1200x800 at 192) and a client at 150% interface scale (12x18 px tiles): independent
     menus, cameras, zooms; clicks hit-tested at each player's own layout; 49 inputs from each
     in a burst without disturbing the host. Host ~48 gfps alone, 46 with one player, 40 with
     two (one extra DF render per player per frame).
   TODO: Windows host support, packaging/installing into the user's Steam DF, upstream
   the DFHack export.
5. **Multiplayer experience** -- in progress (2026-11-23).
   - Sessions. A player is their name (case-insensitive; printable ASCII, 24 chars; "host" is
     reserved). When a connection closes, the player's UI state is *parked* (screen set freed)
     for `rejoin_minutes` (config, default 10) and handed back, with their id (so their
     color), zoom and object refs, when the same name joins again -- verified: leave, rejoin,
     same panel and list selection. A second connection under a connected name replaces the
     first (S_REJECT "you joined again from somewhere else" to the old one, whose state passes
     to the new one once it has closed); that also covers a half-open connection the host has
     not noticed yet. Clients reconnect by themselves when a connection drops after having
     been in the game (every 3 s for up to 5 min; a banner over the last frame says so; Esc
     leaves), never after S_REJECT; each new connection re-fetches textures (ids belong to the
     host process). Parked states are dropped when the world unloads or hosting stops.
   - `dfplex kick PLAYER [REASON]` (state dropped: also unsticks a player),
     `dfplex ban PLAYER|IP|name:NAME` (a connected player is banned by IP), `unban`, `bans`;
     bans live in the config file. The client shows S_REJECT reasons in a banner over the
     frame (S_NOTICE kind 2 lets the host show one too).
   - HUD (`src/hud.cpp`): drawn by the host into every player's frame and its own window, at
     the bottom right above DF's toolbar -- a status line (everyone playing, in their colors;
     why the game is paused) and recent lines (joins/leaves, notices for one participant;
     chat), fading after 20 s. Host-drawn, so any client shows it; a new line re-renders idle
     players at once (HUD revision vs. the one in their last frame).
   - Pause policy (`"pause"` in the config, `dfplex pause POLICY` at runtime): anyone (DF's
     behaviour), host (players' pause key/button undone, with a notice), consensus (anyone
     pauses; resuming waits until everyone who paused has resumed; pausing during someone
     else's pause holds it too, so anyone can step away; pauses by DF itself anyone may
     resume). The pause flag is compared around each fed player input and around the
     host's own feed (vmethod hook on viewscreen_dwarfmodest::feed); a change dfplex did not
     see (DF pausing itself, a click handled outside feed) is checked each update -- under
     consensus a resume behind a holder's back is undone. Verified with host + 2 players.
     Under consensus the pause key toggles one's own hold, DF's pause button takes it and the
     play button lets go (clicks on them are recognised by where `src/buttons.cpp` last drew
     them: DF's pause button does nothing while paused, so the flag alone cannot tell).
     Each participant's frame redraws the two buttons (gps.graphical_interface
     .texpos_button_small: 2/3 pause lit/dark, 4/5 play lit/dark) to show what *they* asked
     for, and the play button in a green copy (`src/tint.cpp`) while the game runs. While
     the game is paused with nobody holding it (DF paused by itself, a world just loaded)
     everyone's buttons show paused.
   - Chat: Ctrl-T (DF's CUSTOM_CTRL_T) opens a one-line box (`src/chatentry.cpp`) -- in the
     client's viewer, or for the host a small DFHack screen over the fortress that keeps the
     game running and drawing underneath (`src/chatscreen.cpp`). The key is caught in the
     same input event (viewer feed / the host's feed hook), not as a DFHack keybinding: those
     run their command a moment later, so letters typed right after Ctrl-T reached the game.
     C_CHAT carries lines and box open/closed (the host shows a typing player more history);
     F_CHAT in S_WELCOME. Lines starting with / are commands (/who, /help). Chat is logged in
     the host's event log. `dfplex chat [TEXT]` from the console. Text is printable ASCII
     (DF's font is CP437).
   - Pings: Ctrl-X (DF's CUSTOM_CTRL_X, otherwise unused) marks the tile under the mouse (or
     the middle of the view) for 10 s: a ring of markers in the marker's color with
     "name: here!" in every view on that z-level, a dot on everyone's minimap, and a HUD line.
     Players' Ctrl-X is caught by the host in their input stream, so any client can ping.
   - Camera: `/follow NAME` keeps your view centered on theirs (z-level included) until you
     move your view yourself (the camera differs from where dfplex left it) or they leave;
     `/goto NAME` and `/goto ping` jump once. Applied with the follower's state live, before
     their input (clicks hit what they see) and before their render.
   - Building placement is per player: `df::global::buildreq` (type being placed, stage,
     material requirements and choices) lives outside main_interface, so two players placing
     at once overwrote each other's (verified: p3 picked Bed, tester picked Chair, both were
     then placing a Chair). It is now part of each UI state, handled like main_interface:
     only ever live at its own address (it holds strings), built in place with DFHack's
     constructor (protected; reached through an empty derived class, then DF's vtable pointer
     restored), swapped with the rest of the state, destroyed in place (choices have virtual
     destructors; requirements, messages plain). uivalid also records the items a stashed
     buildreq points at (material candidates, specific-item choices) and cancels that
     player's placement on swap-in if one is gone. Verified: two players hold Workshop/Chair/
     Bed placements independently of each other and of the host; kicking a player mid-
     placement tears it down cleanly. Not verified: actually placing (needs a real mouse --
     DF reads the pointer position from SDL itself, so simulated or pushed events cannot).
   - Previews: what each participant is about to do is shown in everyone else's view, in
     their color, labelled "name: what (WxH)": a rectangle being dragged out (selection_rect's
     start corner to their mouse tile; dig/channel/... from main_designation_selected,
     stockpile/zone/burrow painting from bottom_mode_selected) or the footprint of the
     building they are placing (their buildreq's position and DFHack's
     Buildings::getCorrectSize). Captured in each participant's pass. Verified: p3's carpenter
     workshop placement shows as a labelled 3x3 outline in the host's and tester's views.
     Both are drawn with DF's own selection box -- its rectangle cursor, tile page CURSORS
     rows 1-3 (RECTANGLE_CURSOR_* in vanilla_interface/graphics/graphics_interface.txt: a
     nine-slice plus pieces for boxes one tile wide or tall), recoloured in the participant's
     colour (`tint::colorize`: their hue at the tile's brightness, 85%) -- written into the
     main viewport's screentexpos_interface where DF draws its own. Without that tile page it
     falls back to an outline of colour markers. Measured with `dfplex viewport-dump [X Y]`
     and `dfplex pin-mouse PLAYER X Y` (a scripted client cannot hold a hover: its own DF
     re-reads the real pointer every frame). Verified: tester's 8x4 and 8x1 dig drags show in
     the host's view as DF's box in blue (an earlier version copied the pieces out of each
     participant's own frame, so until it had seen a big enough box of theirs it showed the
     marker outline).
   - Conflict hints: uivalid's refs say which game objects each participant has open
     (stockpile settings, a zone, a work order, job details, a trade...); two participants with
     the same object open each get a HUD warning "tester also has this stockpile open". DF is
     last-write-wins; this only makes it visible. Verified with a work order's conditions open
     on host and p3 (each warned, tester not). The panel itself is marked too: the largest
     complete DF window frame on screen (gps.graphical_interface.texpos_hover_rectangle, a
     nine-slice; the top bar and minimap frames lack corners) gets orange-tinted copies of its
     frame and background tiles and a "tester is here too" tab on its top edge. An object
     counts only while its panel is showing: DF leaves some pointers set after a panel closes
     (stockpile.cur_bld stays after the stockpile panel goes), which named the host in
     players' warnings after the host had closed it. Verified: tester and p3 with the same
     stockpile open each see the other named on an orange panel, the host (closed) not.
   - Popups (measured 2026-11-23): DF's popup announcements live in world.status.popups and
     are drawn from there, so every participant saw them and anyone's "Okay" dismissed them
     for all; a host clicking "Okay" right away meant players never read them. Since
     2026-12-05 each player has their own queue (src/popups.h), part of their UI state
     (uistate::State::popups, exchanged with it): their list, plus the text box
     (world.status.mega_text) and portrait (mega_portrait_hfid) DF prepares for the front
     one. DF's own code shows and closes the live queue, so a player's "Okay" deletes their
     copy and DF prepares their next. Each frame, pop-ups the game added to the host's queue
     are copied into every player's (kept places too); a new player starts with copies of
     the host's. DF's "Okay" handler (@0x1394eb1) deletes the text box's words, which
     DFHack's MTB_clean only forgets, so dfplex deletes them itself before preparing a
     copy's text box. Verified: host and player each work through their own queue (two
     pop-ups, Okay on either side leaves the other's); a later pop-up reaches both; one
     arriving while a player is away waits for their rejoin; a new player gets what is up;
     at 182x68; stopping hosting with a kept queue. A pop-up caused by the host's own input
     is copied to players too (it cannot be told apart from the game's). First-time help boxes (e.g. Work orders) and DF's help
     guide are per player (their main_interface) and never stop the game when a player opens
     them. DF does stop the game while the *live* interface has its options screen open,
     which while the game runs is the host's: so the host reading the help guide froze every
     player. A hook on viewscreen_dwarfmodest::logic hides the host's help guide (only that
     context) from DF while the game logic runs when players are connected. Verified: ticks
     advance with the host's help open; it still shows and closes normally.
   - Host away from the fortress view: players' frames are rendered inside the host's
     fortress screen, so a world map, a save or the title screen on the host freezes them. The
     host now says why in a banner over their last frame (N_BANNER, cleared on return): world
     map, "saving" (from plotinfo.main.autosave_request -- the save itself blocks the game
     and plugin_onupdate inside the fortress screen, so it is announced when requested), no
     fortress loaded. Clients that draw at their own size no longer get the host-sized title
     screen frames they would skip anyway. Verified 2026-11-23 with two players: world map
     and back; quicksave (state kept); save and return to title (players' states dropped,
     banner), reload (both players back in automatically, fresh menus).
   - In-game window (`scripts/gui/dfplex.lua`, Ctrl-Shift-M anywhere, bound when the plugin
     loads; or `gui/dfplex` in the launcher): start/stop hosting, who may pause, the players
     (with their address and what they have open) and places kept for players who left, kick
     the selected player; or join a game (address, name, password -- remembered in
     dfhack-config/dfplex-join.json) and leave it. It reads `dfplex info` (JSON) once a second
     and acts through the dfplex commands. Installed next to DFHack's own gui scripts
     (`hack/scripts/gui/`; tools/rebuild copies it into the dev games). Verified: pause
     policy cycling and listing players on the host; join from the window on a client at the
     title screen; the joined view offers Leave.
