#pragma once
// Recoloured copies of DF's own textures (interface tiles), for marks drawn into a frame: an
// orange panel, a green play button. Each copy is a DFHack texture made once and kept (DFHack
// 53.17 cannot delete textures safely); DF re-rasterizing a tile at another size makes a new
// copy. Simulation thread only.

#include <cstdint>

namespace dfplex::tint {

struct Rgb {
    uint8_t r, g, b;
};

// `texpos` with every pixel blended toward `to` by `amount` (0..1), alpha kept -- or
// `texpos` itself if it cannot be read.
int64_t blend(int64_t texpos, Rgb to, float amount);
// `texpos` recoloured in `to`'s hue -- each pixel's brightness kept, so the tile still reads as
// itself -- blended in by `amount` (0..1), alpha kept; or `texpos` itself if it cannot be read.
int64_t colorize(int64_t texpos, Rgb to, float amount);

} // namespace dfplex::tint
