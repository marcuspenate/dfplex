#include "hover.h"

#include "df_native.h"

#include "df/announcements_interfacest.h"
#include "df/enabler.h"
#include "df/gamest.h"
#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"
#include "df/init.h"
#include "df/plotinfost.h"
#include "df/world.h"

#include <chrono>
#include <string>
#include <utility>

using df::global::enabler;
using df::global::gps;

namespace dfplex::hover {

namespace {

// DF's GetTickCount on Linux (g_src/win32_compat.cpp): milliseconds since 1970, cut to 32 bits.
// main_interface.last_hover_click_update holds DF's own reading, so it must be the same clock.
uint32_t tick_count() {
    using namespace std::chrono;
    return uint32_t(duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

const native::Functions *functions() {
    std::string err;
    if (!native::resolve(err) || !df::global::ui_look_list || !df::global::ui_look_cursor || !df::global::world)
        return nullptr;
    return &native::fns();
}

} // namespace

void swap(List &l) {
    if (!df::global::ui_look_list || !df::global::ui_look_cursor)
        return;
    std::swap(*df::global::ui_look_list, l.items);
    std::swap(*df::global::ui_look_cursor, l.cursor);
}

// viewscreen_dwarfmodest::logic @0x139d5c5 .. @0x13a2cae
bool update() {
    auto *f = functions();
    auto *game = df::global::game;
    auto *plotinfo = df::global::plotinfo;
    auto *init = df::global::init;
    auto *world = df::global::world;
    if (!f || !game || !plotinfo || !init || !gps || !enabler || !df::global::window_x)
        return false;
    auto &mi = game->main_interface;
    auto none = [&] {
        f->clear_look_list();
        return false;
    };
    // painting zones/stockpiles/burrows, or an old sidebar mode
    if (mi.bottom_mode_selected != df::main_bottom_mode_type::NONE || plotinfo->main.mode != df::ui_sidebar_mode::Default)
        return none();
    // big panels that cover the map
    if (mi.create_work_order.open || mi.info.open || mi.settings.open || mi.view_sheets.open ||
        mi.assign_trade.open || mi.trade.open || mi.stocks.open || mi.assign_display_item.open)
        return none();
    if (mi.announcements.stack.flag.bits.VISIBILITY_ACTIVE && mi.announcements.stack.flag.bits.VISIBILITY_VISIBLE)
        return none();
    if (!enabler->tracking_on)
        return none();
    // the map tile under the mouse
    int32_t tx, ty;
    if (gps->precise_mouse_x < 0 || gps->precise_mouse_y < 0)
        return none();
    if (init->display.flag.is_set(df::init_display_flags::USE_GRAPHICS)) {
        int32_t t = gps->viewport_zoom_factor / 4;
        auto *vp = gps->main_viewport;
        if (!vp || t <= 0)
            return none();
        tx = gps->precise_mouse_x / t;
        ty = gps->precise_mouse_y / t;
        if (tx >= vp->dim_x || ty >= vp->dim_y)
            return none();
    } else {
        tx = gps->mouse_x;
        ty = gps->mouse_y;
        if (tx >= init->display.grid_x || ty >= init->display.grid_y)
            return none();
    }
    int32_t x = tx + *df::global::window_x, y = ty + *df::global::window_y, z = *df::global::window_z;
    if (x < 0 || y < 0 || x >= world->map.x_count || y >= world->map.y_count)
        return none();
    // look again when the tile changes, and every 500 ms (units walk in and out)
    uint32_t now = tick_count();
    uint32_t &last = mi.last_hover_click_update;
    auto &m = mi.last_hover_m;
    bool recent = last <= now && last > now - 500;
    if (recent && m.x == x && m.y == y && m.z == z)
        return false;
    last = now;
    m = df::coord(x, y, z);
    f->look_at(world, x, y, z);
    return true;
}

void restore_map_view() {
    if (auto *f = functions())
        f->prepare_map_view(&df::global::world->viewport);
}

void release(List &l) {
    if (l.items.empty())
        return;
    auto *f = functions();
    if (!f) {
        l.items.clear(); // cannot reach DF's code: leak the entries rather than free them wrongly
        return;
    }
    swap(l);
    f->clear_look_list();
    swap(l);
}

} // namespace dfplex::hover
