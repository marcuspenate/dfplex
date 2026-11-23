#include "presence.h"

#include "modules/Screen.h"
#include "modules/Textures.h"

#include "df/enabler.h"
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
