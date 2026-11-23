#include "chatscreen.h"

#include "chatentry.h"

#include "modules/Screen.h"

#include "df/enabler.h"
#include "df/global_objects.h"

namespace dfplex::chatscreen {

namespace {

class ChatScreen : public DFHack::dfhack_viewscreen {
public:
    ChatScreen(std::function<void(const std::string &)> on_send, std::function<void()> on_close)
        : on_send_(std::move(on_send)), on_close_(std::move(on_close)) {
        entry_.open();
    }
    std::string getFocusString() override { return "dfplex/chat"; }

    // the game keeps running and drawing underneath (as DFHack's ZScreens do)
    void logic() override {
        dfhack_viewscreen::logic();
        if (parent)
            parent->logic();
    }
    void render(uint32_t curtick) override {
        dfhack_viewscreen::render(curtick);
        if (parent)
            parent->render(curtick);
        entry_.draw();
    }
    void feed(std::set<df::interface_key> *keys) override {
        std::string line;
        auto r = entry_.feed(*keys, line);
        df::global::enabler->mouse_lbut = df::global::enabler->mouse_rbut = 0;
        if (r == ChatEntry::Result::Send)
            on_send_(line);
        if (r != ChatEntry::Result::Typing)
            DFHack::Screen::dismiss(this);
    }
    void onDismiss() override {
        if (on_close_)
            on_close_();
        on_close_ = nullptr;
    }

private:
    ChatEntry entry_;
    std::function<void(const std::string &)> on_send_;
    std::function<void()> on_close_;
};

} // namespace

bool show(DFHack::Plugin *plugin, std::function<void(const std::string &)> on_send, std::function<void()> on_close,
          std::string &err) {
    if (!DFHack::Screen::show(std::make_unique<ChatScreen>(std::move(on_send), std::move(on_close)), nullptr, plugin)) {
        err = "could not show the chat box";
        return false;
    }
    return true;
}

} // namespace dfplex::chatscreen
