#pragma once
// One frame = everything DF's renderer reads to draw the screen (see g_src/enabler.cpp
// renderer::display() and g_src/renderer_2d.hpp update_all()/update_*_tile()):
//   - gps interface layer:  screen, screentexpos{,_lower,_anchored,_anchored_x,_anchored_y,_flag}
//   - gps top layer (only when top_in_use): the same arrays with _top
//   - map viewports: main_viewport and the active lower_viewport[0..7], 25 per-cell arrays each
// The host serializes these after DF renders a player's view; the client writes them into its
// own gps and lets DF's renderer draw them. Texture ids are translated on the client.
// Wire widths are fixed: DF's `long` interface arrays travel as int32 (texture ids and pixel
// offsets fit), so a Linux host (8-byte long) can serve a Windows client (4-byte long).

#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace dfplex::textures { class Map; }

namespace dfplex::frame {

constexpr uint32_t kMagic = 0x46504644; // "DFPF"
constexpr uint16_t kVersion = 3; // v3: platform-independent widths (no raw `long`)
constexpr int kViewports = 9;           // 0 = main_viewport, 1..8 = lower_viewport[0..7]

#pragma pack(push, 1)
struct VpInfo {
    uint8_t present;
    uint32_t flag;
    int32_t dim_x, dim_y;
    int32_t clipx[2], clipy[2];
    int32_t screen_x, screen_y;
};
struct Header {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    int32_t dimx, dimy;
    uint8_t top_in_use;
    uint8_t display_title;
    uint8_t pad[2];
    int32_t display_background;
    int32_t viewport_zoom_factor;
    int32_t screen_pixel_x, screen_pixel_y; // host window size (pixels)
    int32_t tile_pixel_x, tile_pixel_y;     // host interface tile size (pixels)
    int64_t texture_base; // host's enabler->textures.init_texture_size
    VpInfo vp[kViewports];
};
#pragma pack(pop)

// Host: serializes the current gps (call on the simulation thread after DF rendered).
void capture(std::vector<uint8_t> &out);

// Host: every texture id >= the header's texture_base referenced by a captured frame.
void referenced_textures(const std::vector<uint8_t> &frame, std::set<int64_t> &out);

// Client: validates `frame` against the local gps and writes it, translating texture ids.
bool apply(const std::vector<uint8_t> &frame, textures::Map &map, std::string &err);

} // namespace dfplex::frame
