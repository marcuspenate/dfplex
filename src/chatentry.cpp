#include "chatentry.h"

#include "modules/Screen.h"

#include "df/enabler.h"
#include "df/global_objects.h"
#include "df/graphic.h"

#include <algorithm>

using df::global::enabler;
using df::global::gps;

namespace dfplex {

ChatEntry::Result ChatEntry::feed(const std::set<df::interface_key> &keys, std::string &out) {
    using K = df::interface_key;
    // take DF's typed text and consume it: DF feeds a keystroke more than once (its key and its
    // text) with the same text still in the buffer, which typed every character twice
    std::string typed;
    for (uint8_t ch : enabler->last_text_input) {
        if (!ch)
            break;
        typed += char(ch);
    }
    enabler->last_text_input[0] = 0;
    if (keys.count(K::LEAVESCREEN)) {
        open_ = false;
        return Result::Cancel;
    }
    if (keys.count(K::SELECT)) {
        open_ = false;
        out = text_;
        return text_.empty() ? Result::Cancel : Result::Send;
    }
    if (keys.count(K::STRING_A000)) { // backspace
        if (!text_.empty())
            text_.pop_back();
        return Result::Typing;
    }
    // DF's font is CP437, so printable ASCII only
    for (uint8_t ch : typed) {
        if (text_.size() >= kMaxChatLength)
            break;
        text_ += (ch >= 0x20 && ch < 0x7f) ? char(ch) : '?';
    }
    return Result::Typing;
}

void ChatEntry::draw() const {
    if (!open_ || !gps || gps->dimx < 40 || gps->dimy < 20)
        return;
    const int right = gps->dimx - 3, row = gps->dimy - 5; // the HUD's status line
    const int w = std::clamp(gps->dimx / 2, 30, 72) + 2;
    const std::string label = " Say: ", hint = "  Enter: send, Esc: cancel ";
    int room = w - int(label.size()) - int(hint.size()) - 1;
    std::string shown = text_;
    if (int(shown.size()) > room)
        shown = shown.substr(shown.size() - size_t(room)); // keep the end (the cursor) visible
    std::string line = label + shown + "_";
    line += std::string(size_t(std::max(0, w - int(line.size()) - int(hint.size()))), ' ');
    int x = std::max(0, right - w);
    DFHack::Screen::Pen pen(' ', DFHack::COLOR_WHITE, DFHack::COLOR_BLUE);
    DFHack::Screen::Pen dim(' ', DFHack::COLOR_GREY, DFHack::COLOR_BLUE);
    DFHack::Screen::paintString(pen, x, row, line);
    DFHack::Screen::paintString(dim, x + int(line.size()), row, hint);
}

} // namespace dfplex
