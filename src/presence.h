#pragma once
// Seeing each other: every participant's mouse cursor is drawn as a colored marker + name on
// the map in everyone else's frame (and in the host's window), as the original DFPlex did with
// its 'X' cursors. Call with the relevant UI state live (simulation thread, inside render).

#include <cstdint>
#include <string>
#include <vector>

namespace dfplex::presence {

struct Cursor {
    int id = 0;           // participant id (0 = host)
    std::string name;
    int color = 0;        // palette index
    int32_t x = 0, y = 0, z = 0; // map tile under the mouse
    bool valid = false;          // mouse is over this participant's window
    int32_t cam_x = 0, cam_y = 0, cam_z = 0; // camera (top-left map tile of their view)
    int32_t cam_w = 0, cam_h = 0;            // their view's size in map tiles
    bool cam_valid = false;
};

// DFHack console color for text in participant color `color` (names, chat).
int label_color(int color);

// Map tile under the live mouse, using the live camera and zoom.
Cursor current(int id, const std::string &name, int color);

// Minimap marks (everyone else's camera box, ping dots) are painted on a copy of DF's minimap,
// never on DF's own texture: DF only repaints the parts of its minimap it knows changed, so
// marks painted on it stayed there for good (ghost boxes all over the minimap). Each frame the
// copy is made afresh from DF's current minimap, so it is never stale either.
//
// Draws every other participant's camera box (in their color) on this frame's minimap copy,
// the way DF draws the live camera's own box.
void draw_minimap_boxes(const std::vector<Cursor> &all, int self_id);
// After drawing a frame (before capturing or showing it): if anything was painted on the
// minimap copy, makes the screen show the copy instead of DF's minimap. Returns the texture the
// frame now shows as the minimap. `for_host_window`: also make DF's renderer re-upload it.
long finish_minimap(bool for_host_window);
// The minimap copy's current texpos (0 = none): its contents differ per view.
long minimap_copy_texpos();

// Paints every cursor except participant `self_id`'s that is on the live camera's z-level and
// inside the view.
void draw_others(const std::vector<Cursor> &all, int self_id);

// What a participant is about to do on the map, before they confirm it: the rectangle they are
// dragging out (digging, stockpile/zone/burrow painting...) or the building they are placing.
struct Intent {
    int id = 0;
    std::string name;
    int color = 0;
    int32_t x1 = 0, y1 = 0, x2 = 0, y2 = 0; // inclusive
    int32_t z1 = 0, z2 = 0;
    std::string what; // "dig", "stockpile", "Workshop/Carpenters" ...
    bool drag = false;  // dragging out a rectangle (not placing a building)
    bool valid = false;
};
// From the live state (call with the participant's state live, after current()).
Intent current_intent(const Cursor &cur);
// After DF has drawn a participant's own frame (their state live): remembers the tiles DF drew
// for the rectangle they are dragging (a nine-slice it picks by tool: dig, chop, stockpile...),
// so everyone else's view can show it the same way.
void capture_drag_box(const Intent &mine);
// Draws everyone else's intent where it crosses the live view, labelled: a rectangle being
// dragged out with DF's own selection box tiles (as captured from their frame), anything else
// (a building being placed, or before their box was seen) outlined in their colour.
void draw_intents(const std::vector<Intent> &all, int self_id);
// Developer: one line per intent (who, rectangle, whether their selection box tiles are known).
std::string describe_intents(const std::vector<Intent> &all);

// "Look here": a map tile someone marked (Ctrl-X), shown to everyone for a few seconds.
struct Ping {
    int by = 0;           // participant id
    std::string name;
    int color = 0;
    int32_t x = 0, y = 0, z = 0;
};
// Paints the pings on the live camera's z-level that are in view (a marker ringed by four
// more, and "name: here") and a dot for every ping on the minimap copy.
void draw_pings(const std::vector<Ping> &pings);

// Someone else has the same object open (a stockpile, a unit, a work order...): tints the
// panel showing it orange and puts "`names` is here too" on its top edge. The panel is the
// largest complete DF window frame on screen (the top bar and minimap frames are partial).
void mark_shared_panel(const std::string &names, bool plural);

} // namespace dfplex::presence
