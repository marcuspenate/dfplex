#include "presence.h"

#include "tint.h"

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
#include "df/interface_setst.h"
#include "df/texture_handlerst.h"
#include "df/tile_pagest.h"

#include <SDL_pixels.h>
#include <SDL_surface.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>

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

// The copy of DF's minimap that other players' boxes and ping dots are painted on (see
// presence.h). One texture per minimap size, kept by DFHack handle: its texpos changes when
// DFHack re-registers textures (loading a world).
struct MinimapCopy { int w, h; uintptr_t handle; };
std::vector<MinimapCopy> g_mm_copies;
SDL_Surface *g_mm_canvas = nullptr; // this frame's copy, already filled from DF's minimap
long g_mm_canvas_texpos = 0, g_mm_source = 0;

SDL_Surface *surface_at(long tp) {
    if (!enabler || tp <= 0 || tp >= (long)enabler->textures.raws.size())
        return nullptr;
    auto *s = static_cast<SDL_Surface *>(enabler->textures.raws[tp]);
    if (!s || !s->pixels || !s->format || s->format->format != SDL_PIXELFORMAT_ABGR8888)
        return nullptr; // bytes R,G,B,A -- the format DF uses for the minimap (and RGBA32)
    return s;
}

// This frame's minimap copy to paint on: on first use, a fresh copy of DF's minimap as it is now.
SDL_Surface *minimap_canvas() {
    if (g_mm_canvas)
        return g_mm_canvas;
    long src_tp = df::global::game->minimap.texpos;
    SDL_Surface *src = surface_at(src_tp);
    if (!src)
        return nullptr;
    auto it = std::find_if(g_mm_copies.begin(), g_mm_copies.end(),
                           [&](const MinimapCopy &c) { return c.w == src->w && c.h == src->h; });
    if (it == g_mm_copies.end()) {
        std::vector<uint32_t> blank(size_t(src->w) * src->h, 0);
        g_mm_copies.push_back({src->w, src->h, DFHack::Textures::createTile(blank, src->w, src->h)});
        it = std::prev(g_mm_copies.end());
    }
    long tp = DFHack::Textures::getTexposByHandle(it->handle);
    SDL_Surface *dst = surface_at(tp);
    if (!dst || dst == src || dst->w != src->w || dst->h != src->h)
        return nullptr;
    for (int y = 0; y < src->h; ++y)
        std::memcpy(static_cast<uint8_t *>(dst->pixels) + size_t(y) * dst->pitch,
                    static_cast<const uint8_t *>(src->pixels) + size_t(y) * src->pitch, size_t(src->w) * 4);
    g_mm_canvas = dst;
    g_mm_canvas_texpos = tp;
    g_mm_source = src_tp;
    return dst;
}

void put_pixel(SDL_Surface *s, int x, int y, const Rgb &c) {
    if (x < 0 || y < 0 || x >= s->w || y >= s->h)
        return;
    auto *p = static_cast<uint8_t *>(s->pixels) + size_t(y) * s->pitch + size_t(x) * 4;
    p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255;
}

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
        in.drag = in.valid = true;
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

namespace {

// DF's rectangle cursor -- the box it draws while you drag out a designation, a stockpile, a
// zone... -- is tile page CURSORS, rows 1-3 (RECTANGLE_CURSOR_* in vanilla_interface's
// graphics_interface.txt; the rows below are the same box for walls, water and failures). Pieces
// by [row][column] within those rows:
//   N_W  N    N_E  N_S_W   N_S    N_S_E
//   W    in   E    N_W_E   S_W_E
//   S_W  S    S_E  W_E     N_S_W_E
const df::tile_pagest *cursor_page() {
    if (!df::global::texture)
        return nullptr;
    for (auto *p : df::global::texture->page)
        if (p && p->token == "CURSORS" && p->page_dim_x >= 6 && p->texpos.size() >= size_t(4 * p->page_dim_x))
            return p;
    return nullptr;
}

// Which rectangle cursor piece (row * 6 + column above) DF draws at map tile (x, y) of the
// intent's rectangle: by which of its sides are the rectangle's edges, with DF's own pieces for
// a rectangle one tile wide or tall.
int rect_piece(int x, int y, const Intent &in) {
    const bool n = y == in.y1, s = y == in.y2, w = x == in.x1, e = x == in.x2;
    int row, col;
    if (n && s) { // one tile tall
        row = w && e ? 2 : 0;
        col = w && e ? 4 : w ? 3 : e ? 5 : 4;
    } else if (w && e) { // one tile wide
        row = n || s ? 1 : 2;
        col = s ? 4 : 3;
    } else {
        row = n ? 0 : s ? 2 : 1;
        col = w ? 0 : e ? 2 : 1;
    }
    return row * 6 + col;
}

// How strongly everyone else's rectangles take their owner's colour.
constexpr float kRectTint = 0.85f;

} // namespace

void draw_intents(const std::vector<Intent> &all, int self_id) {
    auto *vp = gps->main_viewport;
    int32_t t = map_tile_px();
    if (!vp || !vp->screentexpos_interface || t <= 0 || gps->tile_pixel_x <= 0 || gps->tile_pixel_y <= 0)
        return;
    const df::tile_pagest *page = cursor_page();
    const int32_t wx = *df::global::window_x, wy = *df::global::window_y, wz = *df::global::window_z;
    for (auto &in : all) {
        if (!in.valid || in.id == self_id || wz < in.z1 || wz > in.z2)
            continue;
        // clipped to the view
        int x1 = std::max(in.x1 - wx, 0), x2 = std::min(in.x2 - wx, vp->dim_x - 1);
        int y1 = std::max(in.y1 - wy, 0), y2 = std::min(in.y2 - wy, vp->dim_y - 1);
        if (x1 > x2 || y1 > y2)
            continue;
        if (page) { // DF's own selection box, in their colour
            const Rgb c = kPalette[size_t(in.color) % kPalette.size()];
            std::array<int32_t, 18> tiles{}; // by rect_piece, recoloured when first needed
            for (int x = x1; x <= x2; ++x)
                for (int y = y1; y <= y2; ++y) {
                    const int piece = rect_piece(x + wx, y + wy, in);
                    auto &tile = tiles[size_t(piece)];
                    if (!tile)
                        tile = int32_t(tint::colorize(
                            page->texpos[size_t((1 + piece / 6) * page->page_dim_x + piece % 6)], {c.r, c.g, c.b},
                            kRectTint));
                    vp->screentexpos_interface[x * vp->dim_y + y] = tile;
                }
        } else { // no DF graphics to borrow: an outline in their colour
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

std::string describe_intents(const std::vector<Intent> &all) {
    std::string s;
    for (auto &in : all)
        s += " [" + in.name + (in.valid ? "" : " invalid") + (in.drag ? " drag " : " ") + in.what + " " +
             std::to_string(in.x1) + "," + std::to_string(in.y1) + "-" + std::to_string(in.x2) + "," +
             std::to_string(in.y2) + " z" + std::to_string(in.z1) + "-" + std::to_string(in.z2) + "]";
    if (!cursor_page())
        s += " (no CURSORS tile page)";
    return s;
}

void draw_pings(const std::vector<Ping> &pings) {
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
    auto *world = df::global::world;
    int mx = world->map.x_count, my = world->map.y_count;
    SDL_Surface *surf = mx > 0 && my > 0 ? minimap_canvas() : nullptr;
    if (!surf)
        return;
    double s = double(std::min(surf->w, surf->h)) / std::max(mx, my);
    for (auto &p : pings) {
        auto c = kPalette[size_t(p.color) % kPalette.size()];
        int cx = int(p.x * s), cy = int(p.y * s);
        for (int y = cy - 2; y <= cy + 2; ++y)
            for (int x = cx - 2; x <= cx + 2; ++x)
                put_pixel(surf, x, y, c);
    }
}

void draw_minimap_boxes(const std::vector<Cursor> &all, int self_id) {
    auto *world = df::global::world;
    int mx = world->map.x_count, my = world->map.y_count;
    if (mx <= 0 || my <= 0 || !gps->main_viewport)
        return;
    if (std::none_of(all.begin(), all.end(), [&](const Cursor &c) { return c.cam_valid && c.id != self_id; }))
        return;
    SDL_Surface *surf = minimap_canvas();
    if (!surf)
        return;
    // DF draws the camera box at 1 pixel per tile on a 192x192 minimap of a 192x192 map;
    // assume a uniform scale for other map sizes.
    double s = double(std::min(surf->w, surf->h)) / std::max(mx, my);
    int vw = gps->main_viewport->dim_x, vh = gps->main_viewport->dim_y;
    for (auto &c : all) {
        if (!c.cam_valid || c.id == self_id)
            continue;
        auto col = kPalette[c.color % kPalette.size()];
        int w = c.cam_w > 0 ? c.cam_w : vw, h = c.cam_h > 0 ? c.cam_h : vh; // their own view size
        int x0 = int(c.cam_x * s), y0 = int(c.cam_y * s);
        int x1 = int((c.cam_x + w) * s), y1 = int((c.cam_y + h) * s);
        for (int x = x0; x <= x1; ++x) { put_pixel(surf, x, y0, col); put_pixel(surf, x, y1, col); }
        for (int y = y0; y <= y1; ++y) { put_pixel(surf, x0, y, col); put_pixel(surf, x1, y, col); }
    }
}

long finish_minimap(bool for_host_window) {
    long df_tp = df::global::game ? df::global::game->minimap.texpos : 0;
    if (!g_mm_canvas)
        return df_tp;
    long copy = g_mm_canvas_texpos, source = g_mm_source;
    g_mm_canvas = nullptr;
    g_mm_canvas_texpos = g_mm_source = 0;
    // the minimap is an anchored image: every screen cell it covers names its texture
    if (gps && gps->screentexpos_anchored && source > 0) {
        size_t n = size_t(std::max(0, gps->dimx)) * size_t(std::max(0, gps->dimy));
        for (size_t i = 0; i < n; ++i)
            if (gps->screentexpos_anchored[i] == source)
                gps->screentexpos_anchored[i] = copy;
    }
    if (for_host_window && enabler->renderer) // drop the cached GPU copy (anchored-tile key)
        enabler->renderer->clean_cached_tile(int32_t(copy), 1, 1, 1, 0, 0, 0, 1 | 4);
    return copy;
}

void mark_shared_panel(const std::string &names, bool plural) {
    if (names.empty() || !gps || !gps->screentexpos_lower)
        return;
    constexpr tint::Rgb kOrange{255, 140, 0};
    constexpr float kInterior = 0.25f, kFrame = 0.65f; // a hint of orange inside, an orange frame
    auto &hr = gps->graphical_interface.texpos_hover_rectangle; // DF's window frame, [column][row]
    const int w = gps->dimx, h = gps->dimy;
    struct Frame {
        int x1, y1, x2, y2;
        long *lower;
    };
    std::vector<Frame> frames;
    auto scan = [&](long *lower) {
        if (!lower)
            return;
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y) {
                if (lower[x * h + y] != hr[0][0])
                    continue;
                int x2 = -1, y2 = -1;
                for (int xx = x + 1; xx < w && x2 < 0; ++xx)
                    if (lower[xx * h + y] == hr[2][0])
                        x2 = xx;
                for (int yy = y + 1; yy < h && y2 < 0; ++yy)
                    if (lower[x * h + yy] == hr[0][2])
                        y2 = yy;
                if (x2 > 0 && y2 > 0 && lower[x2 * h + y2] == hr[2][2])
                    frames.push_back({x, y, x2, y2, lower});
            }
    };
    scan(gps->screentexpos_lower);
    if (gps->top_in_use)
        scan(gps->screentexpos_top_lower); // popups
    if (frames.empty())
        return;
    auto area = [](const Frame &f) { return (f.x2 - f.x1) * (f.y2 - f.y1); };
    const Frame f = *std::max_element(frames.begin(), frames.end(),
                                      [&](const Frame &a, const Frame &b) { return area(a) < area(b); });
    for (int x = f.x1; x <= f.x2; ++x)
        for (int y = f.y1; y <= f.y2; ++y) {
            long &v = f.lower[x * h + y];
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 3; ++r)
                    if (v == hr[c][r]) {
                        v = long(tint::blend(v, kOrange, c == 1 && r == 1 ? kInterior : kFrame));
                        c = r = 3;
                    }
        }
    // "tester is here too" on the top edge, black on orange
    std::string text = " " + names + (plural ? " are" : " is") + " here too ";
    const int room = f.x2 - f.x1 - 3, tx = f.x1 + 2;
    if (room < 8)
        return;
    if (int(text.size()) > room)
        text.resize(size_t(room));
    DFHack::Screen::paintString(DFHack::Screen::Pen(' ', DFHack::COLOR_BLACK, DFHack::COLOR_BLACK), tx, f.y1, text);
    // DF's palette has no orange: set the cells' colours directly (bytes 1-3 text, 4-6 background;
    // DFHack paints into the popup layer while one is up)
    uint8_t *screen = gps->top_in_use ? gps->screen_top : gps->screen;
    for (int i = 0; i < int(text.size()); ++i) {
        uint8_t *cell = screen + size_t((tx + i) * h + f.y1) * 8;
        cell[1] = cell[2] = cell[3] = 0;
        cell[4] = kOrange.r;
        cell[5] = kOrange.g;
        cell[6] = kOrange.b;
    }
}

long minimap_copy_texpos() {
    long tp = df::global::game ? df::global::game->minimap.texpos : 0;
    SDL_Surface *src = surface_at(tp);
    if (!src)
        return 0;
    for (auto &c : g_mm_copies)
        if (c.w == src->w && c.h == src->h)
            return DFHack::Textures::getTexposByHandle(c.handle);
    return 0;
}

} // namespace dfplex::presence
