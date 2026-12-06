#pragma once
// Calls into Dwarf Fortress's own (closed-source, stripped) code at known addresses.
//
// Addresses are for Steam DF 53.17 linux64 (dwarfort md5 4b49f6497477d4e945769b68a50c3561,
// the same binary DFHack 53.17-r1's symbols.xml "v0.53.17 linux64 STEAM" describes).
// Every function is guarded by a check of its first bytes, so a different binary makes
// resolve() fail instead of jumping into the wrong code.
//
// How they were found (see docs/DESIGN.md, "Finding DF's constructors"):
//   static initializer @0x538aab:  lea rbp,[game]; call 0x1334350 (gamest::gamest)
//                                  __cxa_atexit(0x1328c50 = gamest::~gamest, &game)
//   gamest::gamest  @0x13343aa:    lea rdi,[this+0x78]; call 0x1331150 (main_interface ctor)
//   gamest::~gamest @0x1328d03:    lea rdi,[this+0x78]; call 0x1326500 (main_interface dtor)
//
// The map's hover list (see hover.h), from viewscreen_dwarfmodest::logic @0x139c830:
//   @0x13a2cae: lea rdi,[world]; call 0x1679720 (fill ui_look_list for x, y, z), after storing
//               main_interface.last_hover_click_update / last_hover_m
//   @0x139e509: call 0x1371000 (empty ui_look_list: deletes each entry)
//   0x1679720 starts with call 0x1ea86e0(&world->viewport), which prepares world.viewport
//   (map_viewport) for the current camera and gps->main_viewport.

#include <cstdint>
#include <string>

namespace df { struct main_interface; struct world; struct map_viewport; }

namespace dfplex::native {

using mi_fn = void (*)(df::main_interface *self);
using look_fn = void (*)(df::world *self, int32_t x, int32_t y, int32_t z);
using void_fn = void (*)();
using map_viewport_fn = void (*)(df::map_viewport *self);

struct Functions {
    mi_fn main_interface_ctor = nullptr;
    mi_fn main_interface_dtor = nullptr;
    look_fn look_at = nullptr;                  // fills ui_look_list with what is at x, y, z
    void_fn clear_look_list = nullptr;          // empties ui_look_list
    map_viewport_fn prepare_map_view = nullptr; // world.viewport for the live camera
};

// Resolves and verifies all native functions. Returns false (and sets err) if the running
// binary does not match.
bool resolve(std::string &err);
const Functions &fns();

} // namespace dfplex::native
