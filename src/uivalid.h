#pragma once
// Keeps stashed UI states from pointing at game objects that no longer exist.
//
// DF clears references from the *live* main_interface when it destroys a building, unit, item,
// job or work order. A player's stashed state misses that cleanup, so when it is swapped back in
// DF could follow a dangling pointer. Each player's state is therefore checked on swap-in:
//
//   capture(): at the end of a player's pass, while every pointer is valid, record the id of each
//              game object their state refers to;
//   repair():  right after swapping that state back in, look every id up again; if the object is
//              gone (or the id now names a different object), close the panel that referred to it
//              and clear the pointer, before DF touches it.
//
// Covers the raw game-object pointers in main_interface found by `dfplex scan main_interface`
// (docs/scan/main_interface.tsv). View sheets refer to objects by id and need no repair.

#include <cstdint>
#include <string>
#include <vector>

namespace dfplex::uivalid {

struct Ref {
    uint8_t field;   // index into the field table
    int32_t id;      // id of the object at capture time
    const void *ptr; // the pointer value at capture time
    bool showing = false; // its panel was on screen (DF leaves some pointers set after closing)
};
using Refs = std::vector<Ref>;

// The player's state must be live.
void capture(Refs &out);
// The player's state must be live. Returns a description of what was closed (empty if nothing).
std::string repair(const Refs &refs);

// The game objects a state has open for editing (stockpile settings, a work order, a trade...),
// from its refs: two participants with the same one on screen are told so.
struct Open {
    uint8_t kind;      // object kind (building, unit, item, squad, job, work order)
    int32_t id;
    const char *noun;  // "stockpile", "work order", ...
};
std::vector<Open> open_objects(const Refs &refs);

} // namespace dfplex::uivalid
