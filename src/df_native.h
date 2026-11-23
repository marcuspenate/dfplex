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

#include <string>

namespace df { struct main_interface; }

namespace dfplex::native {

using mi_fn = void (*)(df::main_interface *self);

struct Functions {
    mi_fn main_interface_ctor = nullptr;
    mi_fn main_interface_dtor = nullptr;
};

// Resolves and verifies all native functions. Returns false (and sets err) if the running
// binary does not match.
bool resolve(std::string &err);
const Functions &fns();

} // namespace dfplex::native
