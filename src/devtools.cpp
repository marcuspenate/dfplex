#include "devtools.h"

#include "frame.h"
#include "gpsconst.h"
#include "textures.h"
#include "viewer.h"

#include "ColorText.h"
#include "modules/DFSDL.h"

#include <SDL_events.h>

#include <cstring>
#include <vector>
#include <cctype>
#include <fstream>
#include <mutex>
#include <set>

namespace dfplex::devtools {

namespace {

constexpr uint32_t kFileMagic = 0x58504644; // "DFPX"
constexpr uint32_t kFileVersion = 1;

template <class T> void put(std::ostream &o, const T &v) { o.write(reinterpret_cast<const char *>(&v), sizeof(T)); }
template <class T> bool get(std::istream &i, T &v) { return bool(i.read(reinterpret_cast<char *>(&v), sizeof(T))); }

class FileSource : public viewer::Source {
public:
    std::shared_ptr<const std::vector<uint8_t>> frame;
    std::shared_ptr<const std::vector<int64_t>> constants;
    std::vector<viewer::TextureData> textures; // handed over once

    std::shared_ptr<const std::vector<uint8_t>> latest_frame() override { return frame; }
    std::shared_ptr<const std::vector<int64_t>> gps_constants() override { return constants; }
    std::vector<viewer::TextureData> take_textures() override { return std::move(textures); }
    void request_textures(const std::vector<int64_t> &ids) override { missing += ids.size(); }
    std::string status() override { return "loading"; }
    size_t missing = 0;
};

} // namespace

bool frame_save(DFHack::color_ostream &out, const std::string &file, std::string &err) {
    std::vector<uint8_t> f;
    frame::capture(f);
    auto constants = gpsconst::read();

    std::set<int64_t> ids;
    frame::referenced_textures(f, ids);
    int64_t base = textures::base_count();
    for (auto v : constants)
        if (v > 0 && v >= base)
            ids.insert(v);

    std::ofstream o(file, std::ios::binary);
    if (!o) {
        err = "cannot write " + file;
        return false;
    }
    put(o, kFileMagic);
    put(o, kFileVersion);
    put(o, uint64_t(f.size()));
    o.write(reinterpret_cast<const char *>(f.data()), f.size());
    put(o, uint64_t(constants.size()));
    for (auto v : constants)
        put(o, v);
    put(o, uint64_t(ids.size()));
    size_t bytes = 0;
    std::vector<uint32_t> px;
    for (auto id : ids) {
        int w = 0, h = 0;
        if (!textures::read_rgba(id, w, h, px)) {
            w = h = 0;
            px.clear();
        }
        put(o, id);
        put(o, int32_t(w));
        put(o, int32_t(h));
        o.write(reinterpret_cast<const char *>(px.data()), px.size() * 4);
        bytes += px.size() * 4;
    }
    out.print("saved frame: {} bytes, {} gps constants, {} textures ({} KB of pixels) -> {}\n",
              f.size(), constants.size(), ids.size(), bytes / 1024, file);
    return true;
}

bool frame_show(DFHack::color_ostream &out, const std::string &file, DFHack::Plugin *plugin,
                std::string &err) {
    std::ifstream i(file, std::ios::binary);
    uint32_t magic = 0, version = 0;
    if (!i || !get(i, magic) || !get(i, version) || magic != kFileMagic || version != kFileVersion) {
        err = "not a dfplex frame file: " + file;
        return false;
    }
    auto src = std::make_shared<FileSource>();
    uint64_t n = 0;
    get(i, n);
    auto f = std::make_shared<std::vector<uint8_t>>(n);
    i.read(reinterpret_cast<char *>(f->data()), n);
    get(i, n);
    auto c = std::make_shared<std::vector<int64_t>>(n);
    for (auto &v : *c)
        get(i, v);
    get(i, n);
    for (uint64_t k = 0; k < n && i; ++k) {
        viewer::TextureData t;
        int32_t w = 0, h = 0;
        get(i, t.host_id);
        get(i, w);
        get(i, h);
        t.w = w;
        t.h = h;
        t.rgba.resize(size_t(w) * h);
        i.read(reinterpret_cast<char *>(t.rgba.data()), t.rgba.size() * 4);
        if (w > 0 && h > 0)
            src->textures.push_back(std::move(t));
    }
    if (!i) {
        err = "truncated frame file";
        return false;
    }
    src->frame = f;
    src->constants = c;
    out.print("loaded frame {} bytes, {} constants, {} textures; showing viewer (Esc closes)\n",
              f->size(), c->size(), src->textures.size());
    return viewer::show(src, plugin, err);
}

bool sdl_key(DFHack::color_ostream &out, const std::string &key_name, std::string &err) {
    // A key or a chord like "ctrl+shift+l": keys go down in order and come up in reverse, with
    // the modifier state set, the way a real keyboard reports them (DFHack tracks modifiers
    // from the modifier keys' own events).
    struct K { SDL_Keycode sym; SDL_Scancode sc; uint16_t mod; };
    std::vector<K> keys;
    uint16_t mods = 0;
    size_t pos = 0;
    while (pos <= key_name.size()) {
        size_t plus = key_name.find('+', pos);
        std::string part = key_name.substr(pos, plus == std::string::npos ? std::string::npos : plus - pos);
        pos = plus == std::string::npos ? key_name.size() + 1 : plus + 1;
        std::string low;
        for (char ch : part)
            low += char(std::tolower((unsigned char)ch));
        K k{SDLK_UNKNOWN, SDL_SCANCODE_UNKNOWN, 0};
        if (low == "ctrl") k = {SDLK_LCTRL, SDL_SCANCODE_LCTRL, KMOD_LCTRL};
        else if (low == "shift") k = {SDLK_LSHIFT, SDL_SCANCODE_LSHIFT, KMOD_LSHIFT};
        else if (low == "alt") k = {SDLK_LALT, SDL_SCANCODE_LALT, KMOD_LALT};
        else {
            k.sym = DFHack::DFSDL::DFSDL_GetKeyFromName(part.c_str());
            if (k.sym >= SDLK_a && k.sym <= SDLK_z)
                k.sc = SDL_Scancode(SDL_SCANCODE_A + (k.sym - SDLK_a));
        }
        if (k.sym == SDLK_UNKNOWN) {
            err = "unknown SDL key name: " + part;
            return false;
        }
        keys.push_back(k);
    }
    // Key events only: pushing an SDL2 SDL_TEXTINPUT event crashes inside sdl2-compat/SDL3
    // (SDL3 keeps event text behind a pointer). Keybindings resolve from the key event anyway.
    auto push = [](const K &k, Uint32 type, uint16_t mod) {
        SDL_Event e{};
        e.type = type;
        e.key.type = type;
        e.key.state = type == SDL_KEYDOWN ? SDL_PRESSED : SDL_RELEASED;
        e.key.keysym.sym = k.sym;
        e.key.keysym.scancode = k.sc;
        e.key.keysym.mod = mod;
        DFHack::DFSDL::DFSDL_PushEvent(&e);
    };
    for (auto &k : keys) {
        mods |= k.mod;
        push(k, SDL_KEYDOWN, mods);
    }
    for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
        mods &= ~it->mod;
        push(*it, SDL_KEYUP, mods);
    }
    out.print("pushed SDL keys '{}'\n", key_name);
    return true;
}

} // namespace dfplex::devtools
