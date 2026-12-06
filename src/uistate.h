#pragma once
// Per-player UI state.
//
// DF 53 keeps (almost) all fortress-mode UI state in game->main_interface, a 48 KB struct
// full of self-referential members (SSO strings, std::map headers, widget parent pointers,
// lambdas capturing `this`). The invariant this module maintains:
//
//   Every player's main_interface bytes are only ever *live* at the real address
//   (&game->main_interface). Stashed copies are inert bytes that DF never sees.
//
// So switching players is an in-place byte exchange, and a new player's state is created by
// running DF's own constructor at the live address (with the resident state stashed aside),
// never by copying another player's state. See docs/DESIGN.md.

#include "popups.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace DFHack { class color_ostream; }
namespace df { struct widget_textbox; }

namespace dfplex::uistate {

// Small per-player globals that live outside main_interface. Plain values, copied.
struct ViewGlobals {
    int32_t window_x = 0, window_y = 0, window_z = 0;
    int32_t cursor[3] = {-30000, -30000, -30000};
    int32_t selection_rect[6] = {-30000, -30000, -30000, -30000, -30000, -30000};
    df::widget_textbox *cur_textbox = nullptr; // points into this player's widget tree
    int32_t follow_unit = -1, follow_item = -1;
    // per-player display toggles that DF keeps in global settings
    bool ramp_arrows = false; // d_init.display SHOW_RAMP_ARROWS (key r, D_TOGGLE_RAMP_INDICATORS)
};

// A stashed (not currently live) player UI state.
struct State {
    struct Free { void operator()(void *p) const; };
    std::unique_ptr<void, Free> mi; // sizeof(df::main_interface) bytes, valid only at the live address
    // df::global::buildreq (building placement: type, stage, material choices), the same way:
    // a global outside main_interface that two players placing buildings would otherwise share.
    // Empty if it could not be built (then that player shares the host's).
    std::unique_ptr<void, Free> br;
    // game->minimap (what DF's minimap shows: its contents, its z-level and the camera box DF
    // draws into its texture), drawn into a texture of this state's own: rendering one
    // player's view then never redraws another's minimap. Plain bytes. Empty if no texture
    // could be made (then that player shares the host's).
    std::vector<uint8_t> mm;
    uintptr_t mm_tex = 0; // DFHack handle of the texture `mm` draws into (0: DF's own)
    ViewGlobals view;
    // DF's pop-up announcements (world.status.popups, with the text box and portrait DF shows
    // the front one with): each player reads and closes their own (popups.h).
    popups::Own popups;

    bool empty() const { return !mi; }
};

// The texture id a stashed state's minimap draws into, or -1 if it shares the live one.
int64_t minimap_texpos(const State &s);

// Preconditions shared by all operations below: fortress mode, map loaded, DF's
// fortress viewscreen on top (no pushed screens), core suspended (call from a command or
// a DFHack hook on the simulation thread). Returns false with a reason otherwise.
bool can_operate(std::string &err);

// Builds a brand-new UI state with DF's own constructor (plus the defaults DF applies at
// startup) and returns it stashed. The camera starts where the resident player's is.
bool create(State &out, std::string &err);

// Exchanges the live UI state (and pop-up queue) with `stashed`. Afterwards `stashed` holds
// what was live.
void exchange(State &stashed);

// Destroys a stashed state with DF's own destructor.
bool destroy(State &stashed, std::string &err);

// The building type a stashed state is placing / choosing materials for ("" if none).
std::string placing(const State &s);

// Developer: prints widget-tree sizes and open flags of a stashed state (reads only fields
// that are valid away from the live address: vector sizes, plain values).
void print_stashed(DFHack::color_ostream &out, const State &s);
// ...and of the live state.
void print_live(DFHack::color_ostream &out);

// Developer probe: constructs a main_interface with DF's own constructor in a scratch
// buffer, prints how populated it is next to the live one, then destroys it again.
// Never touches the live state. If diff_file is non-empty, writes a field diff live vs fresh.
bool probe_fresh(DFHack::color_ostream &out, const std::string &diff_file, std::string &err);

} // namespace dfplex::uistate
