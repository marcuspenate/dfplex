#pragma once
// What is under each player's mouse on the map (DF's hover box: "oak", a dwarf's name, ...).
//
// DF keeps one list of what the mouse is over, the global ui_look_list, and fills it in
// viewscreen_dwarfmodest::logic(): when the mouse is over the map and no big panel is open,
// it looks at the tile under the mouse whenever that tile changes, and every 500 ms. The
// render then draws the hover box from that list, if main_interface.last_hover_m is set.
// logic() only runs for the host, so on its own a player's frame never has a hover box.
//
// Each player gets their own list. In their render pass dfplex swaps it in, applies DF's rule
// with their mouse and UI state (calling DF's own look function), and swaps it back out.

#include <cstdint>
#include <vector>

namespace df { struct lookinfost; }

namespace dfplex::hover {

// A player's ui_look_list and ui_look_cursor while they are not live. The entries were made
// by DF and are only ever freed by DF (release(), or DF rebuilding the list while it is live).
struct List {
    std::vector<df::lookinfost *> items;
    int32_t cursor = 0;
};

// Exchanges `l` with DF's live list: call once to make a player's list live, again to put
// it back.
void swap(List &l);

// DF's hover rule for the live UI state and mouse (a player's, in their render pass).
// Returns true if it looked at a tile (DF then also prepared world.viewport for that view:
// call restore_map_view() once the host's state is live again).
bool update();

// Prepares world.viewport for the live (host's) camera again.
void restore_map_view();

// Frees a list's entries with DF's own code (simulation thread, or with DF's main thread
// blocked).
void release(List &l);

} // namespace dfplex::hover
