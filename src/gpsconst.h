#pragma once
// Texture-id tables inside gps that DF's renderer reads directly (floor edges, shadows,
// shallow water, fog...; DF's Linux and Windows layouts are generated from DF's
// g_src/graphics.h into gen/gps_layout.h). DF fills them when a world's graphics load, so a
// client on its title screen has none: the host sends its values once per connection and
// the client writes them translated, restoring its own values on disconnect.

#include <cstdint>
#include <vector>

namespace dfplex::textures { class Map; }

namespace dfplex::gpsconst {

// All table entries, in kGpsTexposTables order.
std::vector<int64_t> read();
void write(const std::vector<int64_t> &values);
// Writes host values translated to local texture ids.
void write_translated(const std::vector<int64_t> &host_values, textures::Map &map);

} // namespace dfplex::gpsconst
