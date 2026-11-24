#pragma once
// Texture ids ("texpos") are indices into DF's texture table, assigned in load order. Host
// and client share the base set DF loads at startup (enabler->textures.init_texture_size
// entries, identical for the same DF version), but a client sitting on its title screen has
// not loaded the host world's graphics (~150k tiles). So ids below the base map to
// themselves, and every other host id is fetched lazily the first time a frame uses it.

#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dfplex::textures {

// Number of textures DF loads at startup (same on host and client for one DF version).
int64_t base_count();

// Host: copies a texture's pixels as SDL_PIXELFORMAT_RGBA32, row-major, w*h entries.
bool read_rgba(int64_t texpos, int &w, int &h, std::vector<uint32_t> &pixels);

// Client: host-id -> local-id translation. Use from the simulation thread only (it
// registers textures with DF through DFHack).
class Map {
public:
    void reset(int64_t host_base);
    int64_t host_base() const { return host_base_; }

    // Local id for a host id. Unknown ids are remembered as missing and drawn blank (0).
    int64_t translate(int64_t host_id) {
        if (host_id <= 0 || host_id < host_base_)
            return host_id;
        auto it = local_.find(host_id);
        if (it != local_.end())
            return it->second;
        missing_.insert(host_id);
        return 0;
    }

    // Registers a texture received from the host. If the host id is already mapped, the host
    // redrew or reused that texture: map it to a fresh local texture and retire the old one.
    void add(int64_t host_id, int w, int h, std::vector<uint32_t> &pixels);
    // Call once per applied frame (inside render, while DF's renderer is idle): retired
    // textures become reusable once neither of DF's two alternating buffer sets can still
    // reference them. They are never deleted: DFHack's Textures::deleteHandle reads the SDL
    // surface after freeing it, which crashes on Windows when another thread has already
    // reused that memory (DFHack 53.17-r1).
    void on_frame_applied();
    bool has(int64_t host_id) const { return local_.count(host_id) != 0; }

    // Ids seen but not yet available, not previously requested. Marks them requested.
    std::vector<int64_t> take_missing();
    size_t size() const { return local_.size(); }
    size_t replaced() const { return replaced_; }

    // Forgets the id mapping. Registered textures are NOT released: DF's two alternating
    // screen-buffer sets may still reference them, and freeing a texture DF draws is a crash
    // (renderer_2d_base::update_anchor_tile dereferences its surface). Textures are
    // deduplicated by content instead, so reconnects reuse them.
    void clear();

private:
    struct Owned { uintptr_t handle; int64_t texpos; };
    struct Retired { Owned tex; int frames_left; };
    // A texture for a changing host id: a spare of the same size, rewritten, or a new one.
    Owned fresh(int w, int h, std::vector<uint32_t> &pixels);

    int64_t host_base_ = 0;
    std::unordered_map<int64_t, int64_t> local_;   // host id -> local texpos
    std::unordered_map<int64_t, Owned> owned_;     // changing host textures: exclusively owned
    std::vector<Retired> retired_;                 // replaced, maybe still on screen
    std::vector<Owned> spare_;                     // replaced and off screen: reused by fresh()
    size_t replaced_ = 0;
    std::unordered_set<int64_t> missing_, requested_;
};

} // namespace dfplex::textures
