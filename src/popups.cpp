#include "popups.h"

#include "modules/Gui.h"

#include "df/global_objects.h"
#include "df/markup_text_boxst.h"
#include "df/markup_text_linkst.h"
#include "df/markup_text_wordst.h"
#include "df/popup_message.h"
#include "df/world.h"

#include <algorithm>
#include <string>
#include <utility>

using df::global::world;

namespace dfplex::popups {

namespace {

df::popup_message *copy(const df::popup_message &p) {
    auto *c = new df::popup_message();
    c->text = p.text;
    c->color = p.color;
    c->bright = p.bright;
    c->portrait_hfid = p.portrait_hfid;
    return c;
}

// Empties a text box the way DF does before preparing the next pop-up (it deletes the words
// and links; DFHack's MTB_clean only forgets them).
void clean(df::markup_text_boxst &t) {
    for (auto *w : t.word)
        delete w;
    for (auto *l : t.link)
        delete l;
    DFHack::Gui::MTB_clean(&t);
}

// The pop-ups of the live queue last seen, to tell new ones (address and text: an address
// can be reused once DF has deleted a pop-up). Compared, never dereferenced.
std::vector<std::pair<const df::popup_message *, std::string>> g_seen;

} // namespace

Own::Own(Own &&o) noexcept
    : list(std::move(o.list)), text(std::exchange(o.text, nullptr)), portrait(o.portrait) {
    o.list.clear();
}

Own &Own::operator=(Own &&o) noexcept {
    if (this != &o) {
        release();
        list = std::move(o.list);
        o.list.clear();
        text = std::exchange(o.text, nullptr);
        portrait = o.portrait;
    }
    return *this;
}

Own::~Own() { release(); }

void Own::release() {
    for (auto *p : list)
        delete p;
    list.clear();
    if (text) {
        clean(*text);
        delete text;
        text = nullptr;
    }
    portrait = -1;
}

// viewscreen_dwarfmodest's "Okay" @0x1394eb1..0x1394f66: clean the text box, parse the front
// pop-up's text into it, width 50, portrait from the pop-up.
void Own::prepare_front() {
    clean(*text);
    portrait = -1;
    if (list.empty())
        return;
    DFHack::Gui::MTB_parse(text, list.front()->text);
    DFHack::Gui::MTB_set_width(text, 50);
    portrait = list.front()->portrait_hfid;
}

void Own::copy_live() {
    release();
    if (!world)
        return;
    text = new df::markup_text_boxst();
    for (auto *p : world->status.popups)
        if (p)
            list.push_back(copy(*p));
    prepare_front();
}

void exchange(Own &o) {
    if (!o.active() || !world)
        return; // shares the host's queue
    auto &st = world->status;
    std::swap(st.popups, o.list);
    auto &t = st.mega_text;
    std::swap(t.word, o.text->word);
    std::swap(t.link, o.text->link);
    std::swap(t.current_width, o.text->current_width);
    std::swap(t.max_y, o.text->max_y);
    std::swap(t.environment, o.text->environment);
    std::swap(st.mega_portrait_hfid, o.portrait);
}

int share_new(const std::vector<Own *> &players) {
    if (!world) {
        g_seen.clear();
        return 0;
    }
    std::vector<const df::popup_message *> fresh;
    decltype(g_seen) now;
    for (auto *p : world->status.popups) {
        if (!p)
            continue;
        now.emplace_back(p, p->text);
        if (std::find(g_seen.begin(), g_seen.end(), now.back()) == g_seen.end())
            fresh.push_back(p);
    }
    g_seen = std::move(now);
    if (fresh.empty())
        return 0;
    for (auto *o : players) {
        if (!o || !o->active())
            continue;
        bool front_changes = o->list.empty();
        for (auto *p : fresh)
            o->list.push_back(copy(*p));
        if (front_changes)
            o->prepare_front();
    }
    return int(fresh.size());
}

} // namespace dfplex::popups
