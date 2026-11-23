#include "uistate.h"

#include "df_native.h"
#include "typescan.h"

#include "ColorText.h"
#include "Core.h"
#include "DataDefs.h"
#include "modules/Gui.h"
#include "modules/World.h"

#include "df/build_req_choicest.h"
#include "df/buildreq.h"
#include "df/curses_text_boxst.h"
#include "df/ui_build_item_req.h"
#include "df/gamest.h"
#include "df/d_init.h"
#include "df/d_init_displayst.h"
#include "df/d_init_flags1.h"
#include "df/global_objects.h"
#include "df/interfacest.h"
#include "df/main_interface.h"
#include "df/plotinfost.h"
#include "df/viewscreen_dwarfmodest.h"
#include "df/widget_container.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <new>

using df::global::game;
using df::global::gview;
using df::global::plotinfo;

namespace dfplex::uistate {

namespace {

constexpr size_t kMiSize = sizeof(df::main_interface);
constexpr std::align_val_t kMiAlign{alignof(std::max_align_t)};

void *alloc_raw(size_t n = kMiSize) { return ::operator new(n, kMiAlign); }

df::main_interface *live() { return &game->main_interface; }

constexpr size_t kBrSize = sizeof(df::buildreq);

// DFHack's buildreq constructor (member initializers, DF's vtable) is protected; a derived
// class with nothing of its own reaches it for placement construction.
struct BuildreqMaker : df::buildreq {
    BuildreqMaker() : df::buildreq(&df::buildreq::_identity) {}
};
static_assert(sizeof(BuildreqMaker) == sizeof(df::buildreq));
df::buildreq *live_br() { return df::global::buildreq; }

// Frees what a buildreq owns the way DF does when placement ends (its choices have virtual
// destructors; requirements and messages are plain), then runs the member destructors.
void destroy_buildreq(df::buildreq *b) {
    for (auto *c : b->choices)
        delete c;
    for (auto *r : b->requirements)
        delete r;
    for (auto *s : b->errors)
        delete s;
    for (auto *s : b->warnings)
        delete s;
    b->choices.clear();
    b->requirements.clear();
    b->errors.clear();
    b->warnings.clear();
    b->~buildreq();
}

// Defaults DF applies after constructing main_interface at startup. Measured with
// `dfplex probe-fresh <file>`: a zero-filled + constructed main_interface differs from the
// idle live one only in these fields and in the hover-instruction help texts.
void apply_startup_defaults(df::main_interface &m, const df::main_interface &reference) {
    m.skill_combat = true;
    m.skill_labor = true;
    m.skill_misc = true;
    m.main_designation_selected = df::main_designation_type::NONE;
    m.main_designation_doing_rectangles = true;
    m.bottom_mode_selected = df::main_bottom_mode_type::NONE;
    m.last_displayed_hover_inst = df::main_hover_instruction::NONE;
    m.hover_compass_stid = -1;
    m.last_hover_m = df::coord(-30000, -30000, -30000);
    m.recenter_indicator_m = df::coord(-30000, -30000, -30000);
    m.unit_selector.flag.whole = 6;
    m.info.creatures.flag.whole = 5;
    m.current_hover = df::main_hover_instruction::NONE;
    m.current_hover_id1 = m.current_hover_id2 = m.current_hover_id3 = -1;
    m.last_displayed_hover_id1 = m.last_displayed_hover_id2 = m.last_displayed_hover_id3 = -1;

    // Help texts: deep copy so this state owns its strings (DF's destructor deletes them).
    for (size_t i = 0; i < m.hover_instruction.size(); ++i) {
        auto &dst = m.hover_instruction[i].text;
        for (auto *s : dst)
            delete s;
        dst.clear();
        for (auto *s : reference.hover_instruction[i].text)
            dst.push_back(new std::string(s ? *s : std::string()));
    }
}

ViewGlobals read_view() {
    ViewGlobals v;
    v.window_x = *df::global::window_x;
    v.window_y = *df::global::window_y;
    v.window_z = *df::global::window_z;
    std::memcpy(v.cursor, df::global::cursor, sizeof(v.cursor));
    std::memcpy(v.selection_rect, df::global::selection_rect, sizeof(v.selection_rect));
    v.cur_textbox = gview->cur_textbox;
    v.follow_unit = plotinfo->follow_unit;
    v.follow_item = plotinfo->follow_item;
    if (auto *d = df::global::d_init)
        v.ramp_arrows = d->display.flags.is_set(df::d_init_flags1::SHOW_RAMP_ARROWS);
    return v;
}

void write_view(const ViewGlobals &v) {
    bool other_level = *df::global::window_z != v.window_z;
    *df::global::window_x = v.window_x;
    *df::global::window_y = v.window_y;
    *df::global::window_z = v.window_z;
    std::memcpy(df::global::cursor, v.cursor, sizeof(v.cursor));
    std::memcpy(df::global::selection_rect, v.selection_rect, sizeof(v.selection_rect));
    gview->cur_textbox = v.cur_textbox;
    plotinfo->follow_unit = v.follow_unit;
    plotinfo->follow_item = v.follow_item;
    if (auto *d = df::global::d_init)
        d->display.flags.set(df::d_init_flags1::SHOW_RAMP_ARROWS, v.ramp_arrows);
    // the minimap is drawn from the camera: redraw it (camera box), and rebuild it only for a
    // different z-level -- `mustmake` also makes DF redraw the whole screen (it sets
    // gps->force_full_display_count), which done on every swap meant full redraws every frame
    game->minimap.update = true;
    if (other_level)
        game->minimap.mustmake = true;
}

void print_stats(DFHack::color_ostream &out, const char *label, const df::main_interface &m) {
    auto kids = [](const df::widget_container &w) { return w.children.size(); };
    out.print("  {:<6} info.children={} creatures={} labor={} justice={} settings.container={} "
              "announcements.stack={} unit_selector={} info.open={} mode={} view_sheets.open={} "
              "bottom_mode={} designation={}\n",
              label, kids(m.info), kids(m.info.creatures), kids(m.info.labor), kids(m.info.justice),
              kids(m.settings.container_widget), kids(m.announcements.stack), kids(m.unit_selector),
              m.info.open, (int)m.info.current_mode, m.view_sheets.open, (int)m.bottom_mode_selected,
              (int)m.main_designation_selected);
    out.print("         flags: info={} creatures={} labor={} justice={} unit_selector={}\n",
              (int)m.info.flag.whole, (int)m.info.creatures.flag.whole, (int)m.info.labor.flag.whole,
              (int)m.info.justice.flag.whole, (int)m.unit_selector.flag.whole);
}

} // namespace

void State::Free::operator()(void *p) const {
    // Only raw storage is freed here; a non-empty State must be destroy()ed first to run
    // DF's destructor (otherwise its heap objects leak, which is safe but wasteful).
    ::operator delete(p, kMiAlign);
}

void print_stashed(DFHack::color_ostream &out, const State &s) {
    if (s.empty())
        return;
    print_stats(out, "stash", *static_cast<const df::main_interface *>(s.mi.get()));
}

void print_live(DFHack::color_ostream &out) { print_stats(out, "live", *live()); }

std::string placing(const State &s) {
    if (!s.br)
        return {};
    // plain fields of the stashed bytes (valid away from the live address)
    auto *b = static_cast<const df::buildreq *>(s.br.get());
    if (b->building_type == df::building_type::NONE)
        return {};
    auto n = ENUM_KEY_STR(building_type, b->building_type);
    return n.empty() ? std::to_string(int(b->building_type)) : n;
}

bool can_operate(std::string &err) {
    if (!native::resolve(err))
        return false;
    if (!DFHack::World::isFortressMode() || !DFHack::Core::getInstance().isMapLoaded()) {
        err = "a fortress must be loaded";
        return false;
    }
    // DFHack's own screens (launcher, overlays, gui/ tools) may sit on top; what matters is
    // that DF's topmost screen is the fortress view and not e.g. the world map or save menu.
    auto top = DFHack::Gui::getDFViewscreen(true);
    if (!df::viewscreen_dwarfmodest::_identity.is_direct_instance(top)) {
        err = "DF's fortress view must be the top DF screen (close the world map/other screens first)";
        return false;
    }
    return true;
}

bool create(State &out, std::string &err) {
    if (!out.empty()) {
        err = "state already exists";
        return false;
    }
    if (!can_operate(err))
        return false;
    auto &f = native::fns();

    std::unique_ptr<void, State::Free> resident(alloc_raw());
    std::unique_ptr<void, State::Free> fresh(alloc_raw());
    auto *res = static_cast<df::main_interface *>(resident.get());

    // 1. move the resident's bytes aside (they stay valid only for the live address)
    std::memcpy(resident.get(), static_cast<void *>(live()), kMiSize);
    // 2. build a new state in place, exactly as DF does at startup: zero-fill + constructor
    std::memset(static_cast<void *>(live()), 0, kMiSize);
    f.main_interface_ctor(live());
    apply_startup_defaults(*live(), *res);
    // 3. take the new bytes, put the resident's back
    std::memcpy(fresh.get(), static_cast<void *>(live()), kMiSize);
    std::memcpy(static_cast<void *>(live()), resident.get(), kMiSize);

    out.mi = std::move(fresh);

    // the same for the building-placement state, with DFHack's constructor for it (which also
    // installs DF's vtable) -- it holds strings, so it too is only ever live at its own address
    if (live_br()) {
        std::unique_ptr<void, State::Free> br_resident(alloc_raw(kBrSize)), br_fresh(alloc_raw(kBrSize));
        std::memcpy(br_resident.get(), static_cast<void *>(live_br()), kBrSize);
        std::memset(static_cast<void *>(live_br()), 0, kBrSize);
        bool ok = true;
        try {
            new (static_cast<void *>(live_br())) BuildreqMaker();
            // the derived class's vtable pointer replaced DF's: put DF's back
            std::memcpy(static_cast<void *>(live_br()), br_resident.get(), sizeof(void *));
            live_br()->building_type = df::building_type::NONE; // "in the Build menu"
        } catch (...) {
            ok = false; // DFHack does not know buildreq's vtable: share the host's
        }
        std::memcpy(br_fresh.get(), static_cast<void *>(live_br()), kBrSize);
        std::memcpy(static_cast<void *>(live_br()), br_resident.get(), kBrSize);
        if (ok)
            out.br = std::move(br_fresh);
    }
    out.view = read_view();
    out.view.cur_textbox = nullptr;
    out.view.follow_unit = out.view.follow_item = -1;
    std::fill(std::begin(out.view.selection_rect), std::end(out.view.selection_rect), -30000);
    return true;
}

void exchange(State &stashed) {
    auto *a = static_cast<uint8_t *>(static_cast<void *>(live()));
    auto *b = static_cast<uint8_t *>(stashed.mi.get());
    std::swap_ranges(a, a + kMiSize, b);
    if (stashed.br && live_br()) {
        auto *x = static_cast<uint8_t *>(static_cast<void *>(live_br()));
        auto *y = static_cast<uint8_t *>(stashed.br.get());
        std::swap_ranges(x, x + kBrSize, y);
    }

    ViewGlobals mine = read_view();
    write_view(stashed.view);
    stashed.view = mine;
}

bool destroy(State &stashed, std::string &err) {
    if (stashed.empty())
        return true;
    // No fortress-view precondition: swap-in, destroy, restore is atomic from DF's point of
    // view (we hold the core), and this must also work while a world is being unloaded.
    if (!native::resolve(err))
        return false;
    // run DF's destructor on these bytes at the address they belong to
    exchange(stashed);
    native::fns().main_interface_dtor(live());
    std::memcpy(static_cast<void *>(live()), stashed.mi.get(), kMiSize);
    if (stashed.br && live_br()) {
        destroy_buildreq(live_br());
        std::memcpy(static_cast<void *>(live_br()), stashed.br.get(), kBrSize);
    }
    write_view(stashed.view);
    stashed.mi.reset();
    stashed.br.reset();
    return true;
}

bool probe_fresh(DFHack::color_ostream &out, const std::string &diff_file, std::string &err) {
    if (!native::resolve(err))
        return false;
    auto &f = native::fns();

    print_stats(out, "live", *live());

    std::unique_ptr<void, State::Free> buf(alloc_raw());
    auto *fresh = static_cast<df::main_interface *>(buf.get());
    // DF's constructor only initializes members with explicit initializers; the real
    // `game` global lives in .bss and is zero-filled by the loader first. Mirror that.
    std::memset(buf.get(), 0, kMiSize);
    f.main_interface_ctor(fresh);
    apply_startup_defaults(*fresh, *live());
    print_stats(out, "fresh", *fresh);
    if (!diff_file.empty()) {
        std::ofstream os(diff_file);
        os << "path\tkind\tlive\tfresh\n";
        int n = diff_instances("main_interface", live(), fresh, os);
        out.print("  {} field differences (after startup defaults) written to {}\n", n, diff_file);
    }
    f.main_interface_dtor(fresh);
    out.print("  fresh state constructed and destroyed OK\n");
    return true;
}

} // namespace dfplex::uistate
