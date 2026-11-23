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

// Draws every other participant's camera box (in their color) into the minimap texture, the
// way DF draws the live camera's own box. DF redraws the minimap continuously, so boxes never
// accumulate. `for_host_window`: also make DF's renderer re-upload the texture.
void draw_minimap_boxes(const std::vector<Cursor> &all, int self_id, bool for_host_window);

// Paints every cursor except participant `self_id`'s that is on the live camera's z-level and
// inside the view.
void draw_others(const std::vector<Cursor> &all, int self_id);

// "Look here": a map tile someone marked (Ctrl-X), shown to everyone for a few seconds.
struct Ping {
    int by = 0;           // participant id
    std::string name;
    int color = 0;
    int32_t x = 0, y = 0, z = 0;
};
// Paints the pings on the live camera's z-level that are in view (a marker ringed by four
// more, and "name: here") and a dot for every ping on the minimap.
void draw_pings(const std::vector<Ping> &pings, bool for_host_window);

} // namespace dfplex::presence
