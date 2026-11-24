#include "tint.h"

#include "modules/Textures.h"

#include "df/enabler.h"
#include "df/global_objects.h"

#include <SDL_pixels.h>
#include <SDL_surface.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <tuple>
#include <vector>

using df::global::enabler;

namespace dfplex::tint {

namespace {

// The RGBA surface at `tp` (bytes R,G,B,A: DF's format for interface tiles), or null.
SDL_Surface *rgba_surface(int64_t tp) {
    if (!enabler || tp <= 0 || tp >= int64_t(enabler->textures.raws.size()))
        return nullptr;
    auto *s = static_cast<SDL_Surface *>(enabler->textures.raws[tp]);
    if (!s || !s->pixels || !s->format || s->format->format != SDL_PIXELFORMAT_ABGR8888 || SDL_MUSTLOCK(s))
        return nullptr;
    return s;
}

struct Copy {
    int w, h;
    uintptr_t handle;
};
// (source texpos, colour, amount in 1/256) -> copy
std::map<std::tuple<int64_t, uint32_t, int>, Copy> g_copies;

uint8_t mix(uint8_t from, uint8_t to, int a256) { return uint8_t((from * (256 - a256) + to * a256) >> 8); }

} // namespace

int64_t blend(int64_t texpos, Rgb to, float amount) {
    SDL_Surface *src = rgba_surface(texpos);
    if (!src)
        return texpos;
    const int a256 = std::clamp(int(amount * 256.0f), 0, 256);
    auto key = std::make_tuple(texpos, uint32_t(to.r) << 16 | uint32_t(to.g) << 8 | to.b, a256);
    if (auto it = g_copies.find(key); it != g_copies.end() && it->second.w == src->w && it->second.h == src->h) {
        int64_t tp = DFHack::Textures::getTexposByHandle(it->second.handle);
        if (rgba_surface(tp))
            return tp;
    }
    std::vector<uint32_t> blank(size_t(src->w) * size_t(src->h), 0);
    uintptr_t handle = DFHack::Textures::createTile(blank, src->w, src->h);
    int64_t tp = DFHack::Textures::getTexposByHandle(handle);
    SDL_Surface *dst = rgba_surface(tp);
    if (!dst || dst->w != src->w || dst->h != src->h)
        return texpos;
    for (int y = 0; y < src->h; ++y) {
        auto *s = static_cast<const uint8_t *>(src->pixels) + size_t(y) * src->pitch;
        auto *d = static_cast<uint8_t *>(dst->pixels) + size_t(y) * dst->pitch;
        for (int x = 0; x < src->w; ++x, s += 4, d += 4) {
            d[0] = mix(s[0], to.r, a256);
            d[1] = mix(s[1], to.g, a256);
            d[2] = mix(s[2], to.b, a256);
            d[3] = s[3];
        }
    }
    g_copies[key] = {src->w, src->h, handle};
    return tp;
}

} // namespace dfplex::tint
