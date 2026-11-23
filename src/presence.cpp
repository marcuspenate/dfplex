#include "presence.h"

#include "modules/Buildings.h"
#include "modules/Screen.h"
#include "modules/Textures.h"

#include "df/buildreq.h"
#include "df/enabler.h"
#include "df/main_interface.h"
#include "df/gamest.h"
#include "df/minimapst.h"
#include "df/renderer.h"
#include "df/world.h"
#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"

#include <SDL_pixels.h>
#include <SDL_surface.h>

#include <algorithm>
#include <array>

using df::global::enabler;
using df::global::gps;

namespace dfplex::presence {

namespace {

struct Rgb { uint8_t r, g, b; };
constexpr std::array<Rgb, 8> kPalette = {{
    {255, 80, 80}, {80, 160, 255}, {90, 220, 90}, {255, 200, 40},
    {220, 90, 255}, {60, 230, 220}, {255, 140, 40}, {240, 240, 240},
}};
// DF console colors closest to the palette, for the name labels.
constexpr std::array<int, 8> kLabelColor = {
    DFHack::COLOR_LIGHTRED, DFHack::COLOR_LIGHTBLUE, DFHack::COLOR_LIGHTGREEN, DFHack::COLOR_YELLOW,
    DFHack::COLOR_LIGHTMAGENTA, DFHack::COLOR_LIGHTCYAN, DFHack::COLOR_BROWN, DFHack::COLOR_WHITE,
};

// A 32x32 square outline in the given color (created once per color, on the host; clients
// fetch it like any other texture).
long marker_texpos(int color) {
    static std::array<uintptr_t, kPalette.size()> handles{};
    auto &h = handles[color % kPalette.size()];
    if (!h) {
        auto c = kPalette[color % kPalette.size()];
        uint32_t px = uint32_t(c.r) | uint32_t(c.g) << 8 | uint32_t(c.b) << 16 | 0xffu << 24; // RGBA32
        std::vector<uint32_t> pixels(32 * 32, 0);
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 32; ++x)
                if (x < 3 || x > 28 || y < 3 || y > 28)
                    pixels[y * 32 + x] = px;
        h = DFHack::Textures::createTile(pixels, 32, 32);
    }
    return DFHack::Textures::getTexposByHandle(h);
}

int32_t map_tile_px() { return gps->viewport_zoom_factor * 32 / 128; }

} // namespace

int label_color(int color) { return kLabelColor[size_t(color) % kLabelColor.size()]; }

Cursor current(int id, const std::string &name, int color) {
    Cursor c;
    c.id = id;
    c.name = name;
    c.color = color;
    c.cam_x = *df::global::window_x;
    c.cam_y = *df::global::window_y;
    c.cam_z = *df::global::window_z;
    c.cam_valid = true;
    if (auto *vp = gps->main_viewport) {
        c.cam_w = vp->dim_x;
        c.cam_h = vp->dim_y;
    }
    int32_t t = map_tile_px();
    if (!enabler->tracking_on || gps->precise_mouse_x < 0 || gps->precise_mouse_y < 0 || t <= 0)
        return c;
    c.x = *df::global::window_x + gps->precise_mouse_x / t;
    c.y = *df::global::window_y + gps->precise_mouse_y / t;
    c.z = *df::global::window_z;
    c.valid = true;
    return c;
}

void draw_others(const std::vector<Cursor> &all, int self_id) {
    auto *vp = gps->main_viewport;
    int32_t t = map_tile_px();
    if (!vp || !vp->screentexpos_interface || t <= 0 || gps->tile_pixel_x <= 0 || gps->tile_pixel_y <= 0)
        return;
    for (auto &c : all) {
        if (!c.valid || c.id == self_id || c.z != *df::global::window_z)
            continue;
        int vx = c.x - *df::global::window_x, vy = c.y - *df::global::window_y;
        if (vx < 0 || vy < 0 || vx >= vp->dim_x || vy >= vp->dim_y)
            continue;
        DFHack::Screen::Pen marker(char(0), int8_t(0), int8_t(0), int(marker_texpos(c.color)));
        DFHack::Screen::paintTile(marker, vx, vy, true);
        // name just above the marker, in interface-tile coordinates
        int sx = vx * t / gps->tile_pixel_x, sy = vy * t / gps->tile_pixel_y - 1;
        if (sy >= 0)
            DFHack::Screen::paintString(
                DFHack::Screen::Pen(' ', kLabelColor[c.color % kLabelColor.size()], DFHack::COLOR_BLACK), sx, sy, c.name);
    }
}

namespace {

// "DIG_DIG" -> "dig", "DIG_STAIRS" -> "stairs", "CHOP" -> "chop"
std::string pretty(std::string key) {
    for (auto &ch : key)
        ch = ch == '_' ? ' ' : char(std::tolower(static_cast<unsigned char>(ch)));
    if (key.rfind("dig ", 0) == 0 && key.size() > 4)
        key = key == "dig dig" ? "dig" : key.substr(4);
    return key;
}

} // namespace

Intent current_intent(const Cursor &cur) {
    Intent in;
    in.id = cur.id;
    in.name = cur.name;
    in.color = cur.color;
    auto &m = df::global::game->main_interface;
    auto *sel = df::global::selection_rect;
    using B = df::main_bottom_mode_type;
    // dragging out a rectangle: from where they started to where the mouse is now
    if (sel && sel->start_x != -30000 && cur.valid) {
        in.x1 = std::min(sel->start_x, cur.x);
        in.x2 = std::max(sel->start_x, cur.x);
        in.y1 = std::min(sel->start_y, cur.y);
        in.y2 = std::max(sel->start_y, cur.y);
        in.z1 = std::min(sel->start_z, cur.z);
        in.z2 = std::max(sel->start_z, cur.z);
        switch (m.bottom_mode_selected) {
        case B::STOCKPILE_PAINT: in.what = "stockpile"; break;
        case B::ZONE_PAINT: in.what = "zone"; break;
        case B::BURROW_PAINT: in.what = "burrow"; break;
        default:
            in.what = m.main_designation_selected != df::main_designation_type::NONE
                          ? pretty(ENUM_KEY_STR(main_designation_type, m.main_designation_selected))
                          : "selecting";
        }
        in.valid = true;
        return in;
    }
    // placing a building: its footprint where it would go
    auto *b = df::global::buildreq;
    if (b && b->building_type != df::building_type::NONE &&
        (m.bottom_mode_selected == B::BUILDING_PLACEMENT || m.bottom_mode_selected == B::BUILDING_PICK_MATERIALS)) {
        df::coord at = m.bottom_mode_selected == B::BUILDING_PICK_MATERIALS ? b->selection_pos : b->pos;
        if (at.x == -30000) {
            if (!cur.valid)
                return in;
            at = df::coord(cur.x, cur.y, cur.z);
        }
        df::coord2d size(1, 1), center(0, 0);
        DFHack::Buildings::getCorrectSize(size, center, b->building_type, b->building_subtype, b->custom_type,
                                          b->direction);
        in.x1 = at.x - center.x;
        in.y1 = at.y - center.y;
        in.x2 = in.x1 + std::max<int>(1, size.x) - 1;
        in.y2 = in.y1 + std::max<int>(1, size.y) - 1;
        in.z1 = in.z2 = at.z;
        in.what = ENUM_KEY_STR(building_type, b->building_type);
        if (b->building_type == df::building_type::Workshop)
            in.what = ENUM_KEY_STR(workshop_type, df::workshop_type(b->building_subtype)) + " workshop";
        else if (b->building_type == df::building_type::Furnace)
            in.what = ENUM_KEY_STR(furnace_type, df::furnace_type(b->building_subtype)) + " furnace";
        in.valid = true;
    }
    return in;
}

void draw_intents(const std::vector<Intent> &all, int self_id) {
    auto *vp = gps->main_viewport;
    int32_t t = map_tile_px();
    if (!vp || t <= 0 || gps->tile_pixel_x <= 0 || gps->tile_pixel_y <= 0)
        return;
    const int32_t wx = *df::global::window_x, wy = *df::global::window_y, wz = *df::global::window_z;
    for (auto &in : all) {
        if (!in.valid || in.id == self_id || wz < in.z1 || wz > in.z2)
            continue;
        // the outline, clipped to the view
        int x1 = std::max(in.x1 - wx, 0), x2 = std::min(in.x2 - wx, vp->dim_x - 1);
        int y1 = std::max(in.y1 - wy, 0), y2 = std::min(in.y2 - wy, vp->dim_y - 1);
        if (x1 > x2 || y1 > y2)
            continue;
        DFHack::Screen::Pen marker(char(0), int8_t(0), int8_t(0), int(marker_texpos(in.color)));
        auto put = [&](int x, int y) { DFHack::Screen::paintTile(marker, x, y, true); };
        for (int x = x1; x <= x2; ++x) {
            if (in.y1 - wy == y1)
                put(x, y1);
            if (in.y2 - wy == y2)
                put(x, y2);
        }
        for (int y = y1; y <= y2; ++y) {
            if (in.x1 - wx == x1)
                put(x1, y);
            if (in.x2 - wx == x2)
                put(x2, y);
        }
        // "name: what (WxH)" just above the top-left corner
        int sx = x1 * t / gps->tile_pixel_x, sy = y1 * t / gps->tile_pixel_y - 1;
        std::string label = " " + in.name + ": " + in.what + " (" + std::to_string(in.x2 - in.x1 + 1) + "x" +
                            std::to_string(in.y2 - in.y1 + 1) + ") ";
        if (sy >= 0)
            DFHack::Screen::paintString(
                DFHack::Screen::Pen(' ', DFHack::COLOR_BLACK, int8_t(label_color(in.color) & 7)), sx, sy, label);
    }
}

void draw_pings(const std::vector<Ping> &pings, bool for_host_window) {
    auto *vp = gps->main_viewport;
    int32_t t = map_tile_px();
    if (pings.empty() || !vp || t <= 0 || gps->tile_pixel_x <= 0 || gps->tile_pixel_y <= 0)
        return;
    for (auto &p : pings) {
        if (p.z != *df::global::window_z)
            continue;
        int vx = p.x - *df::global::window_x, vy = p.y - *df::global::window_y;
        DFHack::Screen::Pen marker(char(0), int8_t(0), int8_t(0), int(marker_texpos(p.color)));
        const int ring[5][2] = {{0, 0}, {-1, 0}, {1, 0}, {0, -1}, {0, 1}};
        for (auto &d : ring) {
            int x = vx + d[0], y = vy + d[1];
            if (x >= 0 && y >= 0 && x < vp->dim_x && y < vp->dim_y)
                DFHack::Screen::paintTile(marker, x, y, true);
        }
        if (vx < 0 || vy < 0 || vx >= vp->dim_x || vy >= vp->dim_y)
            continue;
        int sx = (vx + 2) * t / gps->tile_pixel_x, sy = vy * t / gps->tile_pixel_y;
        DFHack::Screen::paintString(DFHack::Screen::Pen(' ', DFHack::COLOR_BLACK, int8_t(label_color(p.color) & 7)),
                                    sx, sy, " " + p.name + ": here! ");
    }
    // minimap: a dot in the pinger's color
    auto *game = df::global::game;
    auto *world = df::global::world;
    long tp = game->minimap.texpos;
    if (tp <= 0 || tp >= (long)enabler->textures.raws.size())
        return;
    auto *surf = static_cast<SDL_Surface *>(enabler->textures.raws[tp]);
    int mx = world->map.x_count, my = world->map.y_count;
    if (!surf || !surf->pixels || surf->format->format != SDL_PIXELFORMAT_ABGR8888 || mx <= 0 || my <= 0)
        return;
    double s = double(std::min(surf->w, surf->h)) / std::max(mx, my);
    for (auto &p : pings) {
        auto c = kPalette[size_t(p.color) % kPalette.size()];
        int cx = int(p.x * s), cy = int(p.y * s);
        for (int y = cy - 2; y <= cy + 2; ++y)
            for (int x = cx - 2; x <= cx + 2; ++x) {
                if (x < 0 || y < 0 || x >= surf->w || y >= surf->h)
                    continue;
                auto *px = static_cast<uint8_t *>(surf->pixels) + size_t(y) * surf->pitch + size_t(x) * 4;
                px[0] = c.r; px[1] = c.g; px[2] = c.b; px[3] = 255;
            }
    }
    if (for_host_window && enabler->renderer)
        enabler->renderer->clean_cached_tile(int32_t(tp), 1, 1, 1, 0, 0, 0, 1 | 4);
}

void draw_minimap_boxes(const std::vector<Cursor> &all, int self_id, bool for_host_window) {
    auto *game = df::global::game;
    auto *world = df::global::world;
    long tp = game->minimap.texpos;
    if (tp <= 0 || tp >= (long)enabler->textures.raws.size() || !gps->main_viewport)
        return;
    auto *surf = static_cast<SDL_Surface *>(enabler->textures.raws[tp]);
    if (!surf || !surf->pixels || surf->format->format != SDL_PIXELFORMAT_ABGR8888)
        return; // bytes R,G,B,A -- the format DF uses for the minimap
    int mx = world->map.x_count, my = world->map.y_count;
    if (mx <= 0 || my <= 0)
        return;
    // DF draws the camera box at 1 pixel per tile on a 192x192 minimap of a 192x192 map;
    // assume a uniform scale for other map sizes.
    double s = double(std::min(surf->w, surf->h)) / std::max(mx, my);
    int vw = gps->main_viewport->dim_x, vh = gps->main_viewport->dim_y;
    auto put = [&](int x, int y, const Rgb &c) {
        if (x < 0 || y < 0 || x >= surf->w || y >= surf->h)
            return;
        auto *p = static_cast<uint8_t *>(surf->pixels) + size_t(y) * surf->pitch + size_t(x) * 4;
        p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
    };
    bool drew = false;
    for (auto &c : all) {
        if (!c.cam_valid || c.id == self_id)
            continue;
        auto col = kPalette[c.color % kPalette.size()];
        int w = c.cam_w > 0 ? c.cam_w : vw, h = c.cam_h > 0 ? c.cam_h : vh; // their own view size
        int x0 = int(c.cam_x * s), y0 = int(c.cam_y * s);
        int x1 = int((c.cam_x + w) * s), y1 = int((c.cam_y + h) * s);
        for (int x = x0; x <= x1; ++x) { put(x, y0, col); put(x, y1, col); }
        for (int y = y0; y <= y1; ++y) { put(x0, y, col); put(x1, y, col); }
        drew = true;
    }
    if (drew && for_host_window && enabler->renderer) // drop the cached GPU copy (anchored-tile key)
        enabler->renderer->clean_cached_tile(int32_t(tp), 1, 1, 1, 0, 0, 0, 1 | 4);
}

} // namespace dfplex::presence
