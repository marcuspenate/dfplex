#include "textures.h"

#include "modules/DFSDL.h"
#include "modules/Textures.h"

#include "df/enabler.h"
#include "df/enabler_textures.h"
#include "df/global_objects.h"
#include "df/renderer.h"

#include <SDL_pixels.h>
#include <SDL_surface.h>

#include <cstring>

using df::global::enabler;

namespace dfplex::textures {

int64_t base_count() {
    return enabler ? enabler->textures.init_texture_size : 0;
}

bool read_rgba(int64_t texpos, int &w, int &h, std::vector<uint32_t> &pixels) {
    if (!enabler || texpos < 0 || texpos >= (int64_t)enabler->textures.raws.size())
        return false;
    auto *src = static_cast<SDL_Surface *>(enabler->textures.raws[texpos]);
    if (!src)
        return false;
    static SDL_PixelFormat *fmt = DFHack::DFSDL::DFSDL_AllocFormat(SDL_PIXELFORMAT_RGBA32);
    // Converting (not blitting) copies pixels without alpha blending.
    SDL_Surface *conv = DFHack::DFSDL::DFSDL_ConvertSurface(src, fmt, 0);
    if (!conv)
        return false;
    w = conv->w;
    h = conv->h;
    pixels.resize(size_t(w) * h);
    for (int y = 0; y < h; ++y)
        std::memcpy(&pixels[size_t(y) * w], static_cast<uint8_t *>(conv->pixels) + size_t(y) * conv->pitch,
                    size_t(w) * 4);
    DFHack::DFSDL::DFSDL_FreeSurface(conv);
    return true;
}

void Map::reset(int64_t host_base) {
    clear();
    host_base_ = host_base;
}

namespace {
// Process-wide: content hash -> DFHack texture handle. Never released (see Map::clear()).
std::unordered_map<uint64_t, uintptr_t> g_by_content;

uint64_t content_hash(int w, int h, const std::vector<uint32_t> &px) {
    uint64_t x = 1469598103934665603ull; // FNV-1a
    auto mix = [&](uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            x ^= (v >> (8 * i)) & 0xff;
            x *= 1099511628211ull;
        }
    };
    mix(uint32_t(w));
    mix(uint32_t(h));
    for (auto v : px)
        mix(v);
    return x;
}
} // namespace

void Map::add(int64_t host_id, int w, int h, std::vector<uint32_t> &pixels) {
    if (w <= 0 || h <= 0)
        return;
    auto known = local_.find(host_id);
    if (known != local_.end()) {
        // A texture the host keeps changing (minimap, reused ids). Give each version its own
        // local texture -- never edit one DF may have cached on the GPU -- and retire the
        // previous version once it can no longer be on screen.
        auto handle = DFHack::Textures::createTile(pixels, w, h);
        long texpos = DFHack::Textures::getTexposByHandle(handle);
        if (texpos <= 0)
            return;
        if (auto o = owned_.find(host_id); o != owned_.end())
            retired_.push_back({o->second, known->second, 3});
        owned_[host_id] = handle;
        known->second = texpos;
        ++replaced_;
        return;
    }
    uint64_t key = content_hash(w, h, pixels);
    auto it = g_by_content.find(key);
    uintptr_t handle;
    if (it != g_by_content.end()) {
        handle = it->second;
    } else {
        handle = DFHack::Textures::createTile(pixels, w, h);
        g_by_content.emplace(key, handle);
    }
    long texpos = DFHack::Textures::getTexposByHandle(handle);
    if (texpos <= 0)
        return;
    local_[host_id] = texpos;
    missing_.erase(host_id);
}

void Map::on_frame_applied() {
    for (auto it = retired_.begin(); it != retired_.end();) {
        if (--it->frames_left > 0) {
            ++it;
            continue;
        }
        // Drop the renderer's cached GPU copies (keys as built by renderer_2d.hpp for anchored
        // and plain tiles: white, no background, TRANSPARENT_BACKGROUND|CONVERT or CONVERT),
        // then the texture itself. DFHack never hands a deleted slot out again, so a stale
        // cache entry could not be shown for a different texture anyway.
        if (enabler && enabler->renderer) {
            enabler->renderer->clean_cached_tile(int32_t(it->texpos), 1, 1, 1, 0, 0, 0, 1 | 4);
            enabler->renderer->clean_cached_tile(int32_t(it->texpos), 1, 1, 1, 0, 0, 0, 4);
        }
        DFHack::Textures::deleteHandle(it->handle);
        it = retired_.erase(it);
    }
}

std::vector<int64_t> Map::take_missing() {
    std::vector<int64_t> out;
    for (auto id : missing_)
        if (requested_.insert(id).second)
            out.push_back(id);
    missing_.clear();
    return out;
}

void Map::clear() {
    local_.clear();
    missing_.clear();
    requested_.clear();
}

} // namespace dfplex::textures
