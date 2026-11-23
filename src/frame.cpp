#include "frame.h"

#include "textures.h"

#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"
#include "df/viewport_spatter_flag.h"

#include <cstring>

using df::global::gps;

namespace dfplex::frame {

namespace {

// ---- buffer tables ---------------------------------------------------------------------
//
// Each buffer has an in-memory element size (`mem`, as DF lays it out on this platform) and a
// wire element size (`wire`, fixed across platforms). They differ only for DF's `long` arrays
// (8 bytes on Linux, 4 on Windows), which always travel as int32.

enum class Val : uint8_t { Raw, Texpos };

struct CellBuf { // gps interface arrays, dimx*dimy entries
    void *(*ptr)(df::graphic *);
    size_t mem, wire;
    Val val;
};
#define GPS(f, m, w, v) CellBuf{[](df::graphic *g) -> void * { return g->f; }, m, w, Val::v}
#define LONGS(f, v) GPS(f, sizeof(long), 4, v)
const CellBuf kInterface[] = {
    GPS(screen, 8, 8, Raw), // glyph + fg/bg rgb, raw bytes
    LONGS(screentexpos, Texpos),
    LONGS(screentexpos_lower, Texpos),
    LONGS(screentexpos_anchored, Texpos),
    LONGS(screentexpos_anchored_x, Raw),
    LONGS(screentexpos_anchored_y, Raw),
    GPS(screentexpos_flag, 4, 4, Raw),
};
const CellBuf kTop[] = {
    GPS(screen_top, 8, 8, Raw),
    LONGS(screentexpos_top, Texpos),
    LONGS(screentexpos_top_lower, Texpos),
    LONGS(screentexpos_top_anchored, Texpos),
    LONGS(screentexpos_top_anchored_x, Raw),
    LONGS(screentexpos_top_anchored_y, Raw),
    GPS(screentexpos_top_flag, 4, 4, Raw),
};
#undef LONGS
#undef GPS

struct VpBuf { // viewport arrays, dim_x*dim_y entries (fixed-width types: mem == wire)
    void *(*ptr)(df::graphic_viewportst *);
    size_t mem;
    Val val;
};
#define VP(f, v) VpBuf{[](df::graphic_viewportst *p) -> void * { return p->f; }, \
                       sizeof(*((df::graphic_viewportst *)nullptr)->f), Val::v}
const VpBuf kViewport[] = {
    VP(screentexpos_background, Texpos),
    VP(screentexpos_floor_flag, Raw),
    VP(screentexpos_background_two, Texpos),
    VP(screentexpos_liquid_flag, Raw),
    VP(screentexpos_spatter_flag, Raw),
    VP(screentexpos_spatter, Texpos),
    VP(screentexpos_ramp_flag, Raw),
    VP(screentexpos_shadow_flag, Raw),
    VP(screentexpos_building_one, Texpos),
    VP(screentexpos_item, Texpos),
    VP(screentexpos_vehicle, Texpos),
    VP(screentexpos_vermin, Texpos),
    VP(screentexpos_left_creature, Texpos),
    VP(screentexpos, Texpos),
    VP(screentexpos_right_creature, Texpos),
    VP(screentexpos_building_two, Texpos),
    VP(screentexpos_projectile, Texpos),
    VP(screentexpos_high_flow, Texpos),
    VP(screentexpos_top_shadow, Texpos),
    VP(screentexpos_signpost, Texpos),
    VP(screentexpos_upleft_creature, Texpos),
    VP(screentexpos_up_creature, Texpos),
    VP(screentexpos_upright_creature, Texpos),
    VP(screentexpos_designation, Texpos),
    VP(screentexpos_interface, Texpos),
};
#undef VP
static_assert(sizeof(int32_t) == 4 && sizeof(uint64_t) == 8, "fixed-width viewport arrays");

constexpr uint32_t kViewportActive = 1; // GRAPHIC_VIEWPORT_FLAG_ACTIVE

df::graphic_viewportst *viewport(int i) {
    return i == 0 ? gps->main_viewport : gps->lower_viewport[i - 1];
}

// One buffer of a frame, in serialization order.
struct Buf {
    void *mem_ptr; // local array (null if the local viewport is missing)
    size_t n;      // entries
    size_t mem, wire;
    Val val;
};

// Calls fn(Buf) for every buffer of a frame described by `h`, in serialization order, against
// the *local* gps.
template <class Fn> void for_each_buffer(const Header &h, Fn &&fn) {
    size_t cells = size_t(h.dimx) * h.dimy;
    for (auto &b : kInterface)
        fn(Buf{b.ptr(gps), cells, b.mem, b.wire, b.val});
    if (h.top_in_use)
        for (auto &b : kTop)
            fn(Buf{b.ptr(gps), cells, b.mem, b.wire, b.val});
    for (int i = 0; i < kViewports; ++i) {
        if (!h.vp[i].present)
            continue;
        auto *vp = viewport(i);
        size_t n = size_t(h.vp[i].dim_x) * h.vp[i].dim_y;
        for (auto &b : kViewport)
            fn(Buf{vp ? b.ptr(vp) : nullptr, n, b.mem, b.mem, b.val});
    }
}

size_t payload_size(const Header &h) {
    size_t total = 0;
    for_each_buffer(h, [&](const Buf &b) { total += b.n * b.wire; });
    return total;
}

int64_t read_int(const uint8_t *p, size_t width) {
    switch (width) {
    case 4: { int32_t v; std::memcpy(&v, p, 4); return v; }
    case 8: { int64_t v; std::memcpy(&v, p, 8); return v; }
    default: return 0;
    }
}
void write_int(uint8_t *p, size_t width, int64_t v) {
    switch (width) {
    case 4: { int32_t x = int32_t(v); std::memcpy(p, &x, 4); break; }
    case 8: std::memcpy(p, &v, 8); break;
    default: break;
    }
}

bool parse_header(const std::vector<uint8_t> &f, Header &h, std::string &err) {
    if (f.size() < sizeof(Header)) { err = "frame too short"; return false; }
    std::memcpy(&h, f.data(), sizeof(Header));
    if (h.magic != kMagic || h.version != kVersion) { err = "bad frame magic/version"; return false; }
    if (f.size() != sizeof(Header) + payload_size(h)) { err = "frame size mismatch"; return false; }
    return true;
}

} // namespace

void capture(std::vector<uint8_t> &out) {
    Header h{};
    h.magic = kMagic;
    h.version = kVersion;
    h.dimx = gps->dimx;
    h.dimy = gps->dimy;
    h.top_in_use = gps->top_in_use;
    h.display_title = gps->display_title;
    h.display_background = gps->display_background;
    h.viewport_zoom_factor = gps->viewport_zoom_factor;
    h.screen_pixel_x = gps->screen_pixel_x;
    h.screen_pixel_y = gps->screen_pixel_y;
    h.tile_pixel_x = gps->tile_pixel_x;
    h.tile_pixel_y = gps->tile_pixel_y;
    h.texture_base = textures::base_count();
    for (int i = 0; i < kViewports; ++i) {
        auto *vp = viewport(i);
        auto &v = h.vp[i];
        v.present = vp && (vp->flag.whole & kViewportActive) && vp->screentexpos;
        if (!vp)
            continue;
        v.flag = vp->flag.whole;
        v.dim_x = vp->dim_x;
        v.dim_y = vp->dim_y;
        std::memcpy(v.clipx, vp->clipx.data(), sizeof(v.clipx));
        std::memcpy(v.clipy, vp->clipy.data(), sizeof(v.clipy));
        v.screen_x = vp->screen_x;
        v.screen_y = vp->screen_y;
    }
    out.resize(sizeof(Header) + payload_size(h));
    std::memcpy(out.data(), &h, sizeof(Header));
    uint8_t *p = out.data() + sizeof(Header);
    for_each_buffer(h, [&](const Buf &b) {
        auto *src = static_cast<const uint8_t *>(b.mem_ptr);
        if (!src)
            std::memset(p, 0, b.n * b.wire);
        else if (b.mem == b.wire)
            std::memcpy(p, src, b.n * b.wire);
        else
            for (size_t i = 0; i < b.n; ++i)
                write_int(p + i * b.wire, b.wire, read_int(src + i * b.mem, b.mem));
        p += b.n * b.wire;
    });
}

void referenced_textures(const std::vector<uint8_t> &f, std::set<int64_t> &out) {
    Header h;
    std::string err;
    if (!parse_header(f, h, err))
        return;
    const uint8_t *p = f.data() + sizeof(Header);
    for_each_buffer(h, [&](const Buf &b) {
        if (b.val == Val::Texpos)
            for (size_t i = 0; i < b.n; ++i) {
                int64_t v = read_int(p + i * b.wire, b.wire);
                if (v > 0 && v >= h.texture_base)
                    out.insert(v);
            }
        p += b.n * b.wire;
    });
}

bool apply(const std::vector<uint8_t> &f, textures::Map &map, std::string &err) {
    Header h;
    if (!parse_header(f, h, err))
        return false;
    if (h.dimx != gps->dimx || h.dimy != gps->dimy) {
        err = "screen size differs from host (" + std::to_string(h.dimx) + "x" + std::to_string(h.dimy) +
              " vs local " + std::to_string(gps->dimx) + "x" + std::to_string(gps->dimy) + ")";
        return false;
    }
    if (h.texture_base != map.host_base()) {
        err = "texture base changed";
        return false;
    }
    for (int i = 0; i < kViewports; ++i) {
        auto *vp = viewport(i);
        if (h.vp[i].present && (!vp || !vp->screentexpos || vp->dim_x != h.vp[i].dim_x ||
                                vp->dim_y != h.vp[i].dim_y)) {
            err = "map viewport size differs from host (same window size and zoom required)";
            return false;
        }
    }

    const uint8_t *p = f.data() + sizeof(Header);
    for_each_buffer(h, [&](const Buf &b) {
        auto *d = static_cast<uint8_t *>(b.mem_ptr);
        if (b.val == Val::Raw && b.mem == b.wire)
            std::memcpy(d, p, b.n * b.wire);
        else
            for (size_t i = 0; i < b.n; ++i) {
                int64_t v = read_int(p + i * b.wire, b.wire);
                write_int(d + i * b.mem, b.mem, b.val == Val::Texpos ? map.translate(v) : v);
            }
        p += b.n * b.wire;
    });

    gps->top_in_use = h.top_in_use;
    gps->display_title = h.display_title;
    gps->display_background = h.display_background;
    for (int i = 0; i < kViewports; ++i) {
        auto *vp = viewport(i);
        if (!vp)
            continue;
        if (!h.vp[i].present) {
            vp->flag.whole &= ~kViewportActive;
            continue;
        }
        vp->flag.whole = h.vp[i].flag;
        std::memcpy(vp->clipx.data(), h.vp[i].clipx, sizeof(h.vp[i].clipx));
        std::memcpy(vp->clipy.data(), h.vp[i].clipy, sizeof(h.vp[i].clipy));
        vp->screen_x = h.vp[i].screen_x;
        vp->screen_y = h.vp[i].screen_y;
    }
    return true;
}

} // namespace dfplex::frame
