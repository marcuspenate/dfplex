#pragma once
// Per-player screen buffers: each player sees the fortress at their own window size and zoom.
//
// A Set owns its own copy of everything DF draws a frame into that depends on the screen size:
// the gps interface layers (and top layers), the 9 map viewports (main + 8 lower, also listed in
// gps->viewport), the grid dims, clipping, init.display.grid_x/y, the window and interface-tile
// pixel sizes and the map zoom. exchange() swaps all of it with the live gps, so while a player's
// state is live (input and render passes, alongside uistate::exchange) DF and DFHack draw at
// that player's size. DF's renderer keeps its own pointers to the host's buffers and only reads
// them on the main thread, outside render_things, so it never sees a player's set.
//
// Buffers are allocated exactly like DF's renderer::gps_allocate() and
// graphic_viewportst::set_dims_and_allocate() (g_src), with plain new[], so DF may reallocate
// them itself while the set is live.

#include <array>
#include <cstdint>
#include <string>

namespace df { struct graphic_viewportst; }

namespace dfplex::screenset {

// A client's window, as it reports it.
struct Layout {
    int32_t dimx = 0, dimy = 0;       // interface grid (tiles)
    int32_t pixel_x = 0, pixel_y = 0; // window (pixels)
    int32_t tile_x = 0, tile_y = 0;   // interface tile (pixels)
    bool operator==(const Layout &) const = default;
    // Plausible and bounded (a hostile client must not make the host allocate gigabytes).
    bool valid() const;
    std::string str() const;
};

// Map viewport size for a window at a zoom, exactly as DF computes it.
void viewport_dims(int32_t pixel_x, int32_t pixel_y, int32_t zoom, int32_t &dim_x, int32_t &dim_y);

class Set {
public:
    Set() = default;
    ~Set() { destroy(); }
    Set(const Set &) = delete;
    Set &operator=(const Set &) = delete;

    bool empty() const { return !screen_; }
    const Layout &layout() const { return layout_; }
    int32_t zoom() const { return zoom_; }
    int16_t force_full() const { return force_full_; } // diagnostics (meaningful when not live)

    // (Re)allocates everything for `l` at map zoom `zoom`. Must not be live.
    bool create(const Layout &l, int32_t zoom, std::string &err);
    void destroy();

    // Swaps with the live gps: call once to make this set live, again to put it back.
    // Simulation thread, core held, inside or outside render_things.
    void exchange();
    bool live() const { return live_; }

    // Call with the set not live: if the player's zoom changed while it was (DF's zoom keys
    // change gps->viewport_zoom_factor and leave the reshape to DF's main thread, which only
    // ever reshapes the host's viewports), reshape this set's viewports for the new zoom.
    void sync_zoom();
    // Sets this player's zoom (DF's range is 64..256 in steps of 32) and reshapes the
    // viewports. Must not be live.
    void set_zoom(int32_t zoom);

    // Not live: counts down this player's full-redraw request after one of their frames, as DF
    // does for the live state (outside rendering, so never for a stashed player's).
    void frame_done() {
        if (!live_ && force_full_ > 0)
            --force_full_;
    }

    // While live: blanks the interface layers (and the top layers), like graphicst::erasescreen.
    void clear_interface();

    // While live: did DF's main thread reallocate gps underneath us (host window resize)?
    bool hijacked() const;
    // Instead of the second exchange() when hijacked(): keeps the host's new buffers in gps,
    // restores the host's zoom and viewports, and leaves this set empty (to be rebuilt).
    void recover_from_hijack();

private:
    void free_interface();
    void free_viewports();
    void shape_viewports();

    Layout layout_;
    int32_t zoom_ = 0;        // this player's map zoom (gps->viewport_zoom_factor)
    int32_t shaped_zoom_ = 0; // zoom the viewports are currently allocated for
    bool live_ = false;
    uint8_t *live_screen_ = nullptr; // gps->screen as set by exchange() (to detect hijacking)

    // mirrors of the gps fields (swapped with gps by exchange())
    uint8_t *screen_ = nullptr, *screen_limit_ = nullptr;
    long *tex_ = nullptr, *tex_lower_ = nullptr, *tex_anchored_ = nullptr;
    long *tex_anchored_x_ = nullptr, *tex_anchored_y_ = nullptr;
    uint32_t *tex_flag_ = nullptr;
    uint8_t *screen_top_ = nullptr, *screen_top_limit_ = nullptr;
    long *ttex_ = nullptr, *ttex_lower_ = nullptr, *ttex_anchored_ = nullptr;
    long *ttex_anchored_x_ = nullptr, *ttex_anchored_y_ = nullptr;
    uint32_t *ttex_flag_ = nullptr;
    int32_t *refresh_ = nullptr;
    int32_t dimx_ = 0, dimy_ = 0, grid_x_ = 0, grid_y_ = 0;
    std::array<long, 2> clipx_{}, clipy_{};
    int32_t pixel_x_ = 0, pixel_y_ = 0, tile_x_ = 0, tile_y_ = 0;
    // DF redraws the whole interface only while force_full_display_count > 0 (opening or
    // closing a panel sets it) and tracks whether the top layer is in use: both per player,
    // or the host's render would use up a player's redraw request and they would keep stale
    // panels.
    int16_t force_full_ = 2;
    bool top_in_use_ = false;
    std::array<df::graphic_viewportst *, 9> vps_{}; // [0] main, [1..8] lower
};

} // namespace dfplex::screenset
