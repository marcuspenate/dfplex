#include "hud.h"

#include "presence.h"

#include "modules/Screen.h"

#include "df/global_objects.h"
#include "df/graphic.h"

#include <algorithm>

using df::global::gps;

namespace dfplex::hud {

namespace {

constexpr size_t kMaxLines = 200;  // history kept
constexpr size_t kShown = 6;       // lines shown normally
constexpr size_t kShownTyping = 14; // ... while typing

// Splits `text` into pieces of at most `width` characters, at spaces where possible.
std::vector<std::string> wrap(const std::string &text, size_t width) {
    std::vector<std::string> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t n = std::min(width, text.size() - pos);
        if (pos + n < text.size()) {
            size_t sp = text.rfind(' ', pos + n);
            if (sp != std::string::npos && sp > pos)
                n = sp - pos;
        }
        out.push_back(text.substr(pos, n));
        pos += n;
        while (pos < text.size() && text[pos] == ' ')
            ++pos;
    }
    if (out.empty())
        out.emplace_back();
    return out;
}

struct Seg {
    std::string text;
    int fg;
};

void paint(int x, int y, const std::vector<Seg> &segs) {
    for (auto &s : segs) {
        DFHack::Screen::paintString(DFHack::Screen::Pen(' ', int8_t(s.fg), DFHack::COLOR_BLACK), x, y, s.text);
        x += int(s.text.size());
    }
}

int width(const std::vector<Seg> &segs) {
    int w = 0;
    for (auto &s : segs)
        w += int(s.text.size());
    return w;
}

} // namespace

void Board::add(Line l) {
    ++revision_;
    lines_.push_back(std::move(l));
    while (lines_.size() > kMaxLines)
        lines_.pop_front();
}

void Board::say(const Participant &from, const std::string &text) {
    add({Clock::now(), -1, from.color, from.name, text});
}

void Board::announce(const std::string &text) { add({Clock::now(), -1, -1, "", text}); }

void Board::notify(int to, const std::string &text) { add({Clock::now(), to, -1, "", text}); }

void Board::draw(const std::vector<Participant> &players, const std::string &status, const std::string &warning,
                 int self, bool expanded, Clock::time_point now) const {
    if (!gps || gps->dimx < 40 || gps->dimy < 20)
        return;
    const int right = gps->dimx - 3; // clear of DF's elevation slider
    const int bottom = gps->dimy - 5; // just above DF's toolbar
    const size_t maxw = size_t(std::clamp(gps->dimx / 2, 30, 72));

    // status line: everyone playing, in their colors, then why the game is paused
    std::vector<Seg> st;
    for (auto &p : players) {
        if (!st.empty())
            st.push_back({" ", DFHack::COLOR_GREY});
        st.push_back({p.name, presence::label_color(p.color)});
    }
    if (!status.empty())
        st.push_back({"  " + status, DFHack::COLOR_YELLOW});
    st.insert(st.begin(), {" ", DFHack::COLOR_GREY});
    st.push_back({" ", DFHack::COLOR_GREY});
    paint(std::max(0, right - width(st)), bottom, st);

    // recent lines this participant may see, newest last
    std::vector<const Line *> vis;
    for (auto it = lines_.rbegin(); it != lines_.rend(); ++it) {
        if (it->to != -1 && it->to != self)
            continue;
        if (!expanded && now - it->at > kLineTime)
            break;
        vis.push_back(&*it);
        if (vis.size() >= (expanded ? kShownTyping : kShown))
            break;
    }
    std::vector<std::vector<Seg>> rows; // bottom-up: the warning right above the status line
    if (!warning.empty())
        rows.push_back({{" ! " + warning + " ", DFHack::COLOR_LIGHTRED}});
    for (auto *l : vis) {
        std::string head = l->color < 0 ? "* " : l->who + ": ";
        auto pieces = wrap(l->text, maxw - std::min(head.size(), maxw / 2));
        for (size_t i = pieces.size(); i-- > 0;) {
            std::vector<Seg> r;
            if (i == 0)
                r.push_back({" " + head, l->color < 0 ? DFHack::COLOR_LIGHTCYAN : presence::label_color(l->color)});
            else
                r.push_back({std::string(head.size() + 1, ' '), DFHack::COLOR_GREY});
            r.push_back({pieces[i] + " ", l->color < 0 ? DFHack::COLOR_LIGHTCYAN : DFHack::COLOR_WHITE});
            rows.push_back(std::move(r));
        }
    }
    int block = 0;
    for (auto &r : rows)
        block = std::max(block, width(r));
    int x = std::max(0, right - block);
    int y = bottom - 1;
    for (auto &r : rows) {
        if (y < 2)
            break;
        paint(x, y--, r);
    }
}

} // namespace dfplex::hud
