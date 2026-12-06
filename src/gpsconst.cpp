#include "gpsconst.h"

#include "gen/gps_layout.h"
#include "textures.h"

#include "df/global_objects.h"
#include "df/graphic.h"

#include <cstring>
#include <iterator>

using df::global::gps;

namespace dfplex::gpsconst {

// The host sends its table values in its own platform's table order and the client writes
// them with its own layout: both platforms must list the same tables, in the same order,
// with the same counts (only offsets and element sizes may differ).
namespace {
constexpr bool same_text(const char *a, const char *b) {
    while (*a && *a == *b)
        ++a, ++b;
    return *a == *b;
}
constexpr bool platforms_agree() {
    constexpr auto &l = gen::linux64::kGpsTexposTables;
    constexpr auto &w = gen::win64::kGpsTexposTables;
    if (std::size(l) != std::size(w))
        return false;
    for (size_t i = 0; i < std::size(l); ++i)
        if (!same_text(l[i].name, w[i].name) || l[i].count != w[i].count)
            return false;
    return true;
}
} // namespace
static_assert(platforms_agree(), "gen/gps_layout.h: Linux and Windows tables differ; regenerate it");
static_assert(sizeof(df::graphic) == gen::native::kGraphicstSize,
              "DFHack's df::graphic and DF's graphicst disagree on size; regenerate gen/gps_layout.h");

namespace {
uint8_t *base() { return reinterpret_cast<uint8_t *>(gps); }

template <class Fn> void for_each_entry(Fn &&fn) {
    for (auto &t : gen::native::kGpsTexposTables)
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
