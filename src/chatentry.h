#pragma once
// A one-line chat entry box, shared by the client's viewer and the host's chat screen. It sits
// where the HUD's status line is (bottom right, above DF's toolbar) while it is open.
// DF's simulation thread only.

#include <set>
#include <string>

#include "df/interface_key.h"

namespace dfplex {

class ChatEntry {
public:
    enum class Result { Typing, Send, Cancel };

    bool is_open() const { return open_; }
    void open() {
        open_ = true;
        text_.clear();
    }
    void close() { open_ = false; }

    // Takes one input event (keys + DF's text input, which it consumes). Send: `out` holds
    // the line.
    Result feed(const std::set<df::interface_key> &keys, std::string &out);
    // Draws the box (with the screen that is being rendered live).
    void draw() const;

private:
    bool open_ = false;
    std::string text_;
};

constexpr size_t kMaxChatLength = 200;

} // namespace dfplex
