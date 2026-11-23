#include "gpsconst.h"

#include "gen/gps_layout.h"
#include "textures.h"

#include "df/global_objects.h"
#include "df/graphic.h"

#include <cstring>

using df::global::gps;

namespace dfplex::gpsconst {

#ifdef _WIN32
// gen/gps_layout.h holds offsets for the Linux build of DF (GCC layout, 8-byte long). Windows
// lays out graphicst differently, so a Windows client leaves these tables alone (floor edges
// and shadows may then draw imperfectly). TODO: generate a Windows table.
std::vector<int64_t> read() { return {}; }
void write(const std::vector<int64_t> &) {}
void write_translated(const std::vector<int64_t> &, textures::Map &) {}
} // namespace dfplex::gpsconst
#else
static_assert(sizeof(df::graphic) == gen::kGraphicstSize,
              "DFHack's df::graphic and DF's graphicst disagree on size; regenerate gen/gps_layout.h");

namespace {
uint8_t *base() { return reinterpret_cast<uint8_t *>(gps); }

template <class Fn> void for_each_entry(Fn &&fn) {
    for (auto &t : gen::kGpsTexposTables)
        for (size_t i = 0; i < t.count; ++i)
            fn(base() + t.offset + i * t.elem, t.elem);
}
} // namespace

std::vector<int64_t> read() {
    std::vector<int64_t> out;
    for_each_entry([&](uint8_t *p, size_t elem) {
        if (elem == 4) { int32_t v; std::memcpy(&v, p, 4); out.push_back(v); }
        else { int64_t v; std::memcpy(&v, p, 8); out.push_back(v); }
    });
    return out;
}

static void write_impl(const std::vector<int64_t> &values, textures::Map *map) {
    size_t k = 0;
    for_each_entry([&](uint8_t *p, size_t elem) {
        if (k >= values.size())
            return;
        int64_t v = values[k++];
        if (map)
            v = map->translate(v);
        if (elem == 4) { int32_t x = int32_t(v); std::memcpy(p, &x, 4); }
        else std::memcpy(p, &v, 8);
    });
}

void write(const std::vector<int64_t> &values) { write_impl(values, nullptr); }
void write_translated(const std::vector<int64_t> &values, textures::Map &map) { write_impl(values, &map); }

} // namespace dfplex::gpsconst
#endif // _WIN32
