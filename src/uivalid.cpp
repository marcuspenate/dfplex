#include "uivalid.h"

#include <algorithm>

#include "df/build_req_choice_specst.h"
#include "df/build_req_choicest.h"
#include "df/building.h"
#include "df/buildreq.h"
#include "df/building_civzonest.h"
#include "df/building_display_furniturest.h"
#include "df/building_stockpilest.h"
#include "df/building_tradedepotst.h"
#include "df/gamest.h"
#include "df/global_objects.h"
#include "df/item.h"
#include "df/job.h"
#include "df/job_list_link.h"
#include "df/main_interface.h"
#include "df/manager_order.h"
#include "df/squad.h"
#include "df/ui_build_item_req.h"
#include "df/unit.h"
#include "df/world.h"

using df::global::game;
using df::global::world;

namespace dfplex::uivalid {

namespace {

enum class Kind : uint8_t { Building, Unit, Item, Squad, Job, ManagerOrder };

struct Field {
    const char *name;
    const char *noun; // what two players would both be editing (null: not an edit)
    Kind kind;
    void **(*slot)(df::main_interface &);
    void (*close)(df::main_interface &);
    bool (*showing)(const df::main_interface &); // its panel is on screen (not just a pointer DF left set)
};

#define SLOT(expr) [](df::main_interface &m) -> void ** { return reinterpret_cast<void **>(&(m.expr)); }
#define CLOSE(...) [](df::main_interface &m) { __VA_ARGS__; }
#define SHOWING(...) [](const df::main_interface &m) -> bool { return __VA_ARGS__; }

void close_bottom_mode(df::main_interface &m) { m.bottom_mode_selected = df::main_bottom_mode_type::NONE; }

using BM = df::main_bottom_mode_type;
using IM = df::info_interface_mode_type;

const Field kFields[] = {
    {"stockpile panel", "stockpile", Kind::Building, SLOT(stockpile.cur_bld),
     CLOSE(m.stockpile.cur_bld = nullptr; close_bottom_mode(m)),
     SHOWING(m.bottom_mode_selected == BM::STOCKPILE || m.bottom_mode_selected == BM::STOCKPILE_PAINT)},
    {"zone panel", "zone", Kind::Building, SLOT(civzone.cur_bld),
     CLOSE(m.civzone.cur_bld = nullptr; m.civzone.list.clear(); m.civzone.zone_just_created.clear();
           close_bottom_mode(m)),
     SHOWING(m.bottom_mode_selected == BM::ZONE || m.bottom_mode_selected == BM::ZONE_PAINT)},
    {"stockpile settings", "stockpile", Kind::Building, SLOT(custom_stockpile.abd),
     CLOSE(m.custom_stockpile.open = false; m.custom_stockpile.abd = nullptr; m.custom_stockpile.sp = nullptr;
           m.custom_stockpile.sub_mode_ptr.clear()),
     SHOWING(m.custom_stockpile.open)},
    {"job details (building)", "building", Kind::Building, SLOT(job_details.bld),
     CLOSE(m.job_details.open = false; m.job_details.jb = nullptr; m.job_details.wq = nullptr;
           m.job_details.bld = nullptr),
     SHOWING(m.job_details.open)},
    {"job details (job)", "job", Kind::Job, SLOT(job_details.jb),
     CLOSE(m.job_details.open = false; m.job_details.jb = nullptr; m.job_details.wq = nullptr;
           m.job_details.bld = nullptr),
     SHOWING(m.job_details.open)},
    {"job details (work order)", "work order", Kind::ManagerOrder, SLOT(job_details.wq),
     CLOSE(m.job_details.open = false; m.job_details.jb = nullptr; m.job_details.wq = nullptr;
           m.job_details.bld = nullptr),
     SHOWING(m.job_details.open)},
    {"trade depot", "trade depot", Kind::Building, SLOT(trade.bld),
     CLOSE(m.trade.open = false; m.trade.bld = nullptr; m.trade.merchant_trader = nullptr;
           m.trade.fortress_trader = nullptr),
     SHOWING(m.trade.open)},
    {"trade (merchant)", "trade", Kind::Unit, SLOT(trade.merchant_trader),
     CLOSE(m.trade.open = false; m.trade.merchant_trader = nullptr),
     SHOWING(m.trade.open)},
    {"trade (broker)", nullptr, Kind::Unit, SLOT(trade.fortress_trader),
     CLOSE(m.trade.open = false; m.trade.fortress_trader = nullptr),
     SHOWING(m.trade.open)},
    {"assign trade goods", "trade depot", Kind::Building, SLOT(assign_trade.trade_depot_bld),
     CLOSE(m.assign_trade.open = false; m.assign_trade.trade_depot_bld = nullptr),
     SHOWING(m.assign_trade.open)},
    {"display furniture", "display", Kind::Building, SLOT(assign_display_item.display_bld),
     CLOSE(m.assign_display_item.open = false; m.assign_display_item.display_bld = nullptr),
     SHOWING(m.assign_display_item.open)},
    {"display furniture job", "display", Kind::Building, SLOT(buildjob.display_furniture_bld),
     CLOSE(m.buildjob.display_furniture_bld = nullptr),
     SHOWING(m.view_sheets.open)},
    {"naming (item)", "item name", Kind::Item, SLOT(name_creator.name_item_ptr),
     CLOSE(m.name_creator.open = false; m.name_creator.name_item_ptr = nullptr; m.name_creator.name = nullptr),
     SHOWING(m.name_creator.open)},
    {"alert (unit)", nullptr, Kind::Unit, SLOT(announcement_alert.viewing_unit),
     CLOSE(m.announcement_alert.viewing_unit = nullptr),
     SHOWING(false)},
    {"justice (convict)", "conviction", Kind::Unit, SLOT(info.justice.selected_convict),
     CLOSE(m.info.justice.selected_convict = nullptr),
     SHOWING(m.info.open && m.info.current_mode == IM::JUSTICE)},
    {"squad naming", "squad name", Kind::Squad, SLOT(view.name_squad),
     CLOSE(m.view.name_squad = nullptr; m.view.naming_squad = false),
     SHOWING(m.squads.open || m.view.naming_squad)},
    {"squad position", "squad", Kind::Squad, SLOT(ap_squad),
     CLOSE(m.ap_squad = nullptr; m.assigning_position = false),
     SHOWING(m.assigning_position)},
    {"work order conditions", "work order", Kind::ManagerOrder, SLOT(info.work_orders.conditions.wq),
     CLOSE(m.info.work_orders.conditions.open = false; m.info.work_orders.conditions.wq = nullptr),
     SHOWING(m.info.work_orders.conditions.open)},
    {"work order (editing)", "work order", Kind::ManagerOrder, SLOT(info.work_orders.entering_wq),
     CLOSE(m.info.work_orders.entering_wq = nullptr),
     SHOWING(m.info.open && m.info.current_mode == IM::WORK_ORDERS && m.info.work_orders.entering_number)},
    {"work order (b)", "work order", Kind::ManagerOrder, SLOT(info.work_orders.b_entering_wq),
     CLOSE(m.info.work_orders.b_entering_wq = nullptr),
     SHOWING(m.info.open && m.info.current_mode == IM::WORK_ORDERS && m.info.work_orders.b_entering_number)},
};
#undef SLOT
#undef CLOSE
#undef SHOWING

int32_t id_of(Kind k, const void *p) {
    switch (k) {
    case Kind::Building: return static_cast<const df::building *>(p)->id;
    case Kind::Unit: return static_cast<const df::unit *>(p)->id;
    case Kind::Item: return static_cast<const df::item *>(p)->id;
    case Kind::Squad: return static_cast<const df::squad *>(p)->id;
    case Kind::Job: return static_cast<const df::job *>(p)->id;
    case Kind::ManagerOrder: return static_cast<const df::manager_order *>(p)->id;
    }
    return -1;
}

const void *lookup(Kind k, int32_t id) {
    switch (k) {
    case Kind::Building: return df::building::find(id);
    case Kind::Unit: return df::unit::find(id);
    case Kind::Item: return df::item::find(id);
    case Kind::Squad: return df::squad::find(id);
    case Kind::Job:
        for (auto *l = world->jobs.list.next; l; l = l->next)
            if (l->item && l->item->id == id)
                return l->item;
        return nullptr;
    case Kind::ManagerOrder:
        for (auto *o : world->manager_orders.all)
            if (o && o->id == id)
                return o;
        return nullptr;
    }
    return nullptr;
}

// Items the building-placement state (df::global::buildreq, per player) points at: the
// material candidates of each requirement and the specific items offered as choices.
constexpr uint8_t kBuildreqItem = 250;

// Ends a player's building placement: what DF does when they leave it, minus the UI.
void cancel_placement(df::main_interface &m) {
    auto *b = df::global::buildreq;
    m.bottom_mode_selected = df::main_bottom_mode_type::NONE;
    if (!b)
        return;
    for (auto *c : b->choices)
        delete c;
    for (auto *r : b->requirements)
        delete r;
    b->choices.clear();
    b->requirements.clear();
    b->building_type = df::building_type::NONE;
    b->stage = df::build_req_mode(0);
}

} // namespace

void capture(Refs &out) {
    out.clear();
    auto &m = game->main_interface;
    for (uint8_t i = 0; i < std::size(kFields); ++i) {
        void *p = *kFields[i].slot(m);
        if (p)
            out.push_back({i, id_of(kFields[i].kind, p), p, kFields[i].showing(m)});
    }
    if (auto *b = df::global::buildreq) {
        for (auto *r : b->requirements)
            if (r)
                for (auto *it : r->candidates)
                    if (it)
                        out.push_back({kBuildreqItem, it->id, it});
        for (auto *c : b->choices)
            if (auto *spec = virtual_cast<df::build_req_choice_specst>(c); spec && spec->candidate)
                out.push_back({kBuildreqItem, spec->candidate->id, spec->candidate});
    }
}

std::vector<Open> open_objects(const Refs &refs) {
    std::vector<Open> out;
    for (auto &r : refs) {
        if (r.field >= std::size(kFields) || !kFields[r.field].noun || !r.showing)
            continue;
        Open o{uint8_t(kFields[r.field].kind), r.id, kFields[r.field].noun};
        if (std::none_of(out.begin(), out.end(), [&](const Open &x) { return x.kind == o.kind && x.id == o.id; }))
            out.push_back(o);
    }
    return out;
}

std::string repair(const Refs &refs) {
    auto &m = game->main_interface;
    std::string closed;
    bool placement_ok = true;
    for (auto &r : refs) {
        if (r.field == kBuildreqItem) {
            if (placement_ok && lookup(Kind::Item, r.id) != r.ptr)
                placement_ok = false;
            continue;
        }
        auto &f = kFields[r.field];
        void *now = *f.slot(m);
        if (now != r.ptr)
            continue; // already changed (or closed by an earlier repair)
        if (lookup(f.kind, r.id) == r.ptr)
            continue; // still alive
        f.close(m);
        closed += (closed.empty() ? "" : ", ") + std::string(f.name);
    }
    if (!placement_ok) { // an item they could build with is gone: start their placement over
        cancel_placement(m);
        closed += (closed.empty() ? "" : ", ") + std::string("building placement");
    }
    return closed;
}

} // namespace dfplex::uivalid
