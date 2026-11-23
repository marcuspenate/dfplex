#include "screenset.h"

#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"
#include "df/viewport_spatter_flag.h"
#include "df/init.h"
#include "df/init_display.h"

#include <algorithm>
#include <cstring>
#include <type_traits>
#include <utility>

using df::global::gps;

namespace dfplex::screenset {

namespace {

constexpr int kViewports = 9; // main + gps->lower_viewport[8]

template <class T> void alloc_zeroed(T *&p, size_t n) {
    p = new T[n];
    std::memset(static_cast<void *>(p), 0, n * sizeof(T));
}
template <class T> void free_array(T *&p) {
    delete[] p;
    p = nullptr;
}

df::graphic_viewportst *&live_viewport(int i) {
    return i == 0 ? gps->main_viewport : gps->lower_viewport[i - 1];
}

// Every per-cell array of a viewport: current layers, their _old copies (the renderer's change
// detection) and the two helper arrays -- the full list from set_dims_and_allocate().
#define VIEWPORT_ARRAYS(X)                                                                         \
    X(screentexpos) X(screentexpos_background) X(screentexpos_background_two)                     \
    X(screentexpos_floor_flag) X(screentexpos_spatter_flag) X(screentexpos_spatter)               \
    X(screentexpos_liquid_flag) X(screentexpos_ramp_flag) X(screentexpos_shadow_flag)             \
    X(screentexpos_building_one) X(screentexpos_building_two) X(screentexpos_top_shadow)          \
    X(screentexpos_item) X(screentexpos_vehicle) X(screentexpos_projectile)                       \
    X(screentexpos_high_flow) X(screentexpos_vermin) X(screentexpos_signpost)                     \
    X(screentexpos_left_creature) X(screentexpos_right_creature) X(screentexpos_upleft_creature)  \
    X(screentexpos_up_creature) X(screentexpos_upright_creature) X(screentexpos_designation)      \
    X(screentexpos_interface)                                                                      \
    X(screentexpos_old) X(screentexpos_background_old) X(screentexpos_background_two_old)         \
    X(screentexpos_floor_flag_old) X(screentexpos_spatter_flag_old) X(screentexpos_spatter_old)   \
    X(screentexpos_liquid_flag_old) X(screentexpos_ramp_flag_old) X(screentexpos_shadow_flag_old) \
    X(screentexpos_building_one_old) X(screentexpos_building_two_old)                             \
    X(screentexpos_top_shadow_old) X(screentexpos_item_old) X(screentexpos_vehicle_old)           \
    X(screentexpos_projectile_old) X(screentexpos_high_flow_old) X(screentexpos_vermin_old)       \
    X(screentexpos_signpost_old) X(screentexpos_left_creature_old)                                \
    X(screentexpos_right_creature_old) X(screentexpos_upleft_creature_old)                        \
    X(screentexpos_up_creature_old) X(screentexpos_upright_creature_old)                          \
    X(screentexpos_designation_old) X(screentexpos_interface_old)                                 \
    X(core_tree_species_plus_one) X(shadow_tree_species_plus_one)

void free_viewport_arrays(df::graphic_viewportst *vp) {
#define FREE(f) free_array(vp->f);
    VIEWPORT_ARRAYS(FREE)
#undef FREE
}

// graphic_viewportst::set_dims_and_allocate() + clear_screen(): every array zeroed, then the
// background layers set to black (current and _old), clipping to the whole viewport.
void allocate_viewport(df::graphic_viewportst *vp, int32_t dx, int32_t dy) {
    free_viewport_arrays(vp);
    vp->dim_x = dx;
    vp->dim_y = dy;
    size_t n = size_t(dx) * dy;
#define ALLOC(f) alloc_zeroed(vp->f, n);
    VIEWPORT_ARRAYS(ALLOC)
#undef ALLOC
    int32_t black = gps->black_background_texpos[0];
    for (size_t i = 0; i < n; ++i) {
        vp->screentexpos_background[i] = black;
        vp->screentexpos_background_old[i] = black;
    }
    vp->clipx[0] = 0;
    vp->clipx[1] = dx - 1;
    vp->clipy[0] = 0;
    vp->clipy[1] = dy - 1;
}

} // namespace

bool Layout::valid() const {
    return dimx >= 40 && dimy >= 20 && dimx <= 1000 && dimy <= 500 && pixel_x >= 320 && pixel_y >= 200 &&
           pixel_x <= 16384 && pixel_y <= 16384 && tile_x >= 4 && tile_y >= 4 && tile_x <= 128 && tile_y <= 128;
}

std::string Layout::str() const {
    return std::to_string(dimx) + "x" + std::to_string(dimy) + " tiles, " + std::to_string(pixel_x) + "x" +
           std::to_string(pixel_y) + " px, " + std::to_string(tile_x) + "x" + std::to_string(tile_y) + " px tiles";
}

void viewport_dims(int32_t px, int32_t py, int32_t zoom, int32_t &dx, int32_t &dy) {
    // graphic_viewportst::shape_viewport_according_by_pixel_size (zoom 128 is the same formula)
    int32_t dim = zoom * 32 / 128;
    if (dim <= 0)
        dim = 32;
    dx = px / dim + (px % dim != 0);
    dy = py / dim + (py % dim != 0);
}

bool Set::create(const Layout &l, int32_t zoom, std::string &err) {
    if (live_) {
        err = "screen set is live";
        return false;
    }
    if (!l.valid()) {
        err = "implausible window layout " + l.str();
        return false;
    }
    destroy();
    layout_ = l;
    zoom_ = zoom;
    // renderer::gps_allocate()
    size_t n = size_t(l.dimx) * l.dimy;
    alloc_zeroed(screen_, n * 8);
    alloc_zeroed(tex_, n);
    alloc_zeroed(tex_lower_, n);
    alloc_zeroed(tex_anchored_, n);
    alloc_zeroed(tex_anchored_x_, n);
    alloc_zeroed(tex_anchored_y_, n);
    alloc_zeroed(tex_flag_, n);
    alloc_zeroed(screen_top_, n * 8);
    alloc_zeroed(ttex_, n);
    alloc_zeroed(ttex_lower_, n);
    alloc_zeroed(ttex_anchored_, n);
    alloc_zeroed(ttex_anchored_x_, n);
    alloc_zeroed(ttex_anchored_y_, n);
    alloc_zeroed(ttex_flag_, n);
    alloc_zeroed(refresh_, n);
    // graphicst::resize()
    dimx_ = grid_x_ = l.dimx;
    dimy_ = grid_y_ = l.dimy;
    screen_limit_ = screen_ + n * 8;
    screen_top_limit_ = screen_top_ + n * 8;
    clipx_ = {0, l.dimx - 1};
    clipy_ = {0, l.dimy - 1};
    pixel_x_ = l.pixel_x;
    pixel_y_ = l.pixel_y;
    tile_x_ = l.tile_x;
    tile_y_ = l.tile_y;
    force_full_ = 2; // first render of a new set: everything
    top_in_use_ = false;
    // viewports, flagged like the host's (lower ones are activated by DF's depth rendering)
    for (int i = 0; i < kViewports; ++i) {
        vps_[i] = new df::graphic_viewportst();
        if (auto *host = live_viewport(i))
            vps_[i]->flag = host->flag;
    }
    shape_viewports();
    return true;
}

void Set::shape_viewports() {
    int32_t dx, dy;
    viewport_dims(layout_.pixel_x, layout_.pixel_y, zoom_, dx, dy);
    for (auto *vp : vps_)
        if (vp)
            allocate_viewport(vp, dx, dy);
    shaped_zoom_ = zoom_;
    force_full_ = 2;
}

void Set::free_interface() {
    free_array(screen_);
    free_array(tex_);
    free_array(tex_lower_);
    free_array(tex_anchored_);
    free_array(tex_anchored_x_);
    free_array(tex_anchored_y_);
    free_array(tex_flag_);
    free_array(screen_top_);
    free_array(ttex_);
    free_array(ttex_lower_);
    free_array(ttex_anchored_);
    free_array(ttex_anchored_x_);
    free_array(ttex_anchored_y_);
    free_array(ttex_flag_);
    free_array(refresh_);
    screen_limit_ = screen_top_limit_ = nullptr;
}

void Set::free_viewports() {
    for (auto *&vp : vps_) {
        if (!vp)
            continue;
        free_viewport_arrays(vp);
        delete vp; // trivial destructor: arrays freed above
        vp = nullptr;
    }
}

void Set::destroy() {
    if (live_)
        return; // never free buffers gps is pointing at
    free_interface();
    free_viewports();
    layout_ = {};
    zoom_ = shaped_zoom_ = 0;
}

void Set::exchange() {
    using std::swap;
    swap(gps->screen, screen_);
    swap(gps->screen_limit, screen_limit_);
    swap(gps->screentexpos, tex_);
    swap(gps->screentexpos_lower, tex_lower_);
    swap(gps->screentexpos_anchored, tex_anchored_);
    swap(gps->screentexpos_anchored_x, tex_anchored_x_);
    swap(gps->screentexpos_anchored_y, tex_anchored_y_);
    swap(gps->screentexpos_flag, tex_flag_);
    swap(gps->screen_top, screen_top_);
    swap(gps->screen_top_limit, screen_top_limit_);
    swap(gps->screentexpos_top, ttex_);
    swap(gps->screentexpos_top_lower, ttex_lower_);
    swap(gps->screentexpos_top_anchored, ttex_anchored_);
    swap(gps->screentexpos_top_anchored_x, ttex_anchored_x_);
    swap(gps->screentexpos_top_anchored_y, ttex_anchored_y_);
    swap(gps->screentexpos_top_flag, ttex_flag_);
    swap(gps->screentexpos_refresh_buffer, refresh_);
    swap(gps->dimx, dimx_);
    swap(gps->dimy, dimy_);
    swap(df::global::init->display.grid_x, grid_x_);
    swap(df::global::init->display.grid_y, grid_y_);
    swap(gps->clipx, clipx_);
    swap(gps->clipy, clipy_);
    swap(gps->screen_pixel_x, pixel_x_);
    swap(gps->screen_pixel_y, pixel_y_);
    swap(gps->tile_pixel_x, tile_x_);
    swap(gps->tile_pixel_y, tile_y_);
    swap(gps->viewport_zoom_factor, zoom_);
    swap(gps->force_full_display_count, force_full_);
    swap(gps->top_in_use, top_in_use_);
    // viewports, including their entries in gps->viewport (main + lower, in that order)
    std::array<df::graphic_viewportst *, kViewports> before;
    for (int i = 0; i < kViewports; ++i) {
        before[i] = live_viewport(i);
        live_viewport(i) = vps_[i];
        vps_[i] = before[i];
    }
    for (auto &entry : gps->viewport)
        for (int i = 0; i < kViewports; ++i)
            if (entry == before[i]) {
                entry = live_viewport(i);
                break;
            }
    live_ = !live_;
    live_screen_ = live_ ? gps->screen : nullptr;
}

void Set::clear_interface() {
    if (!live_)
        return;
    size_t n = size_t(gps->dimx) * gps->dimy;
    for (auto *scr : {gps->screen, gps->screen_top}) {
        std::memset(scr, 0, n * 8);
        for (size_t i = 0; i < n; ++i)
            scr[i * 8] = ' ';
    }
    for (auto *a : {gps->screentexpos, gps->screentexpos_lower, gps->screentexpos_anchored, gps->screentexpos_top,
                    gps->screentexpos_top_lower, gps->screentexpos_top_anchored})
        std::memset(a, 0, n * sizeof(long));
    for (auto *f : {gps->screentexpos_flag, gps->screentexpos_top_flag})
        std::memset(f, 0, n * sizeof(uint32_t));
}

void Set::sync_zoom() {
    if (live_ || empty() || zoom_ == shaped_zoom_)
        return;
    shape_viewports();
}

void Set::set_zoom(int32_t zoom) {
    if (live_ || empty())
        return;
    zoom_ = zoom;
    sync_zoom();
}

bool Set::hijacked() const {
    // while live, gps holds this player's buffers; DF's main thread reallocating the host's
    // (a window resize) in the meantime would have replaced gps->screen
    return live_ && gps->screen != live_screen_;
}

void Set::recover_from_hijack() {
    if (!live_)
        return;
    // DF's main thread ran gps_allocate() (host window resized) while this set was live: gps
    // now holds the host's *new* interface buffers, dims, clipping and pixel sizes, and DF
    // freed the old ones -- which are what this set holds. Keep gps's, forget ours (do not free
    // them), put back the host's zoom and viewport objects, and let DF reshape those.
    gps->viewport_zoom_factor = zoom_;
    gps->force_full_display_count = std::max<int16_t>(force_full_, 2);
    gps->top_in_use = top_in_use_;
    std::array<df::graphic_viewportst *, kViewports> players;
    for (int i = 0; i < kViewports; ++i) {
        players[i] = live_viewport(i);
        live_viewport(i) = vps_[i];
    }
    for (auto &entry : gps->viewport)
        for (int i = 0; i < kViewports; ++i)
            if (entry == players[i]) {
                entry = live_viewport(i);
                break;
            }
    gps->main_thread_requesting_reshape = true;
    // the player's interface buffers were overwritten in gps (leaked); its viewports are back
    screen_ = screen_limit_ = screen_top_ = screen_top_limit_ = nullptr;
    tex_ = tex_lower_ = tex_anchored_ = tex_anchored_x_ = tex_anchored_y_ = nullptr;
    ttex_ = ttex_lower_ = ttex_anchored_ = ttex_anchored_x_ = ttex_anchored_y_ = nullptr;
    tex_flag_ = ttex_flag_ = nullptr;
    refresh_ = nullptr;
    vps_ = players;
    live_ = false;
    live_screen_ = nullptr;
    free_viewports();
    layout_ = {};
    zoom_ = shaped_zoom_ = 0;
}

} // namespace dfplex::screenset
