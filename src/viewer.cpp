#include "viewer.h"

#include "log.h"

#include <algorithm>

#include "chatentry.h"
#include "frame.h"
#include "gpsconst.h"
#include "protocol.h"
#include "textures.h"
#include "window.h"

#include "modules/Screen.h"

#include "df/enabler.h"
#include "df/renderer.h"
#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <initializer_list>

using df::global::enabler;
using df::global::gps;

namespace dfplex::viewer {

namespace {

// gps state the viewer overwrites; restored when it closes.
struct SavedGps {
    std::vector<int64_t> constants;
    int32_t screen_pixel_x = 0, screen_pixel_y = 0, zoom = 0;
    bool top_in_use = false, display_title = false;
    int32_t display_background = 0;
    std::array<uint32_t, frame::kViewports> vp_flag{};

    void save() {
        constants = gpsconst::read();
        screen_pixel_x = gps->screen_pixel_x;
        screen_pixel_y = gps->screen_pixel_y;
        zoom = gps->viewport_zoom_factor;
        top_in_use = gps->top_in_use;
        display_title = gps->display_title;
        display_background = gps->display_background;
        for (int i = 0; i < frame::kViewports; ++i)
            if (auto vp = i == 0 ? gps->main_viewport : gps->lower_viewport[i - 1])
                vp_flag[i] = vp->flag.whole;
    }
    void restore() {
        gpsconst::write(constants);
        gps->top_in_use = top_in_use;
        gps->display_title = display_title;
        gps->display_background = display_background;
        for (int i = 0; i < frame::kViewports; ++i)
            if (auto vp = i == 0 ? gps->main_viewport : gps->lower_viewport[i - 1])
                vp->flag.whole = vp_flag[i];
        blank_buffers();
        gps->force_full_display_count = 2;
    }
    // Window size and zoom are given back only once the viewer is gone for good (see
    // ~ViewerScreen): resizing reallocates every screen buffer, which must not happen while
    // this screen can still be drawn.
    void restore_layout() const {
        window::set_zoom(zoom);
        if (gps->screen_pixel_x != screen_pixel_x || gps->screen_pixel_y != screen_pixel_y)
            window::request_size(screen_pixel_x, screen_pixel_y);
    }

    // Clears the interface layers so nothing of the remote frame lingers, in both of DF's
    // buffer sets: gps and the renderer swap theirs every frame. Cells are emptied (all zero,
    // as DF allocates them), not set to black spaces: a screen that leaves cells alone, like
    // the title screen's top layer, would show those spaces as a black window.
    static void blank_buffers() {
        size_t cells = size_t(gps->dimx) * gps->dimy;
        auto blank = [&](uint8_t *scr, uint8_t *scr_top, std::initializer_list<long *> tex,
                         std::initializer_list<uint32_t *> flags) {
            for (auto *b : {scr, scr_top})
                if (b)
                    std::memset(b, 0, cells * 8);
            for (auto *a : tex)
                if (a)
                    std::memset(a, 0, cells * sizeof(long));
            for (auto *f : flags)
                if (f)
                    std::memset(f, 0, cells * sizeof(uint32_t));
        };
        blank(gps->screen, gps->screen_top,
              {gps->screentexpos, gps->screentexpos_lower, gps->screentexpos_anchored, gps->screentexpos_top,
               gps->screentexpos_top_lower, gps->screentexpos_top_anchored},
              {gps->screentexpos_flag, gps->screentexpos_top_flag});
        if (auto *r = enabler ? enabler->renderer : nullptr)
            blank(r->screen, r->screen_top,
                  {r->screentexpos, r->screentexpos_lower, r->screentexpos_anchored, r->screentexpos_top,
                   r->screentexpos_top_lower, r->screentexpos_top_anchored},
                  {r->screentexpos_flag, r->screentexpos_top_flag});
    }
};

class ViewerScreen;
ViewerScreen *g_screen = nullptr;

class ViewerScreen : public DFHack::dfhack_viewscreen {
public:
    static constexpr uint64_t kAlive = 0x5649455745524f4bull; // "VIEWEROK"
    explicit ViewerScreen(std::shared_ptr<Source> src) : src_(std::move(src)) {
        fprintf(stderr, "dfplex viewer %p: created\n", (void *)this);
    }
    ~ViewerScreen() override {
        fprintf(stderr, "dfplex viewer %p: destroyed (restore_pending=%d)\n", (void *)this, int(restore_pending_));
        alive_ = 0;
        src_.reset(); // stop networking first
        if (restore_pending_)
            saved_.restore_layout();
    }

    std::string getFocusString() override { return "dfplex/viewer"; }

    void onShow() override {
        g_screen = this;
        saved_.save();
    }
    void onDismiss() override {
        fprintf(stderr, "dfplex viewer %p: dismissed\n", (void *)this);
        saved_.restore();
        restore_pending_ = true;
        map_.clear();
        if (g_screen == this)
            g_screen = nullptr;
    }

    void logic() override {
        dfhack_viewscreen::logic();
        src_->on_logic();
        if (src_->closed())
            DFHack::Screen::dismiss(this);
    }

    void render(uint32_t) override {
        if (alive_ != kAlive) {
            fprintf(stderr, "dfplex viewer %p: render() on a DESTROYED viewer\n", (void *)this);
            return;
        }
        if (DFHack::Screen::isDismissed(this)) {
            if (!logged_dismissed_render_)
                fprintf(stderr, "dfplex viewer %p: render() after dismiss\n", (void *)this);
            logged_dismissed_render_ = true;
            return; // closing: our state is being torn down
        }
        ++n_render_;
        if (auto sess = src_->session(); sess != session_) {
            if (session_ != 0)
                dfplex::log("viewer: new connection; fetching textures again");
            session_ = sess;
            initialized_ = false; // texture ids belong to the host process: start over
        }
        auto f = src_->latest_frame();
        if (!f) {
            auto b = src_->banner();
            message(b.empty() ? src_->status() : b);
            return;
        }
        // The map must know the host's texture base before any texture is added (reset()
        // clears it), so textures stay queued in the source until the first frame arrives.
        if (!initialized_) {
            frame::Header h;
            std::memcpy(&h, f->data(), sizeof(h));
            map_.reset(h.texture_base);
            initialized_ = true;
            dfplex::log("viewer: first frame: host grid " + std::to_string(h.dimx) + "x" + std::to_string(h.dimy) +
                        ", window " + std::to_string(h.screen_pixel_x) + "x" + std::to_string(h.screen_pixel_y) +
                        ", tiles " + std::to_string(h.tile_pixel_x) + "x" + std::to_string(h.tile_pixel_y) +
                        ", zoom " + std::to_string(h.viewport_zoom_factor) + ", texture base " +
                        std::to_string(h.texture_base) + "; ours: grid " + std::to_string(gps->dimx) + "x" +
                        std::to_string(gps->dimy) + ", window " + std::to_string(gps->screen_pixel_x) + "x" +
                        std::to_string(gps->screen_pixel_y) + ", tiles " + std::to_string(gps->tile_pixel_x) +
                        "x" + std::to_string(gps->tile_pixel_y) + ", zoom " +
                        std::to_string(gps->viewport_zoom_factor));
            gps->force_full_display_count = 2;
        }
        for (auto &t : src_->take_textures())
            map_.add(t.host_id, t.w, t.h, t.rgba);

        src_->report_layout({gps->dimx, gps->dimy, gps->screen_pixel_x, gps->screen_pixel_y, gps->tile_pixel_x,
                             gps->tile_pixel_y});
        if (!match_layout(*f)) {
            ++n_layout_skip_;
            return;
        }
        if (auto c = src_->gps_constants())
            gpsconst::write_translated(*c, map_);

        std::string err;
        if (!frame::apply(*f, map_, err)) {
            ++n_apply_err_;
            last_err_ = err;
            message("dfplex: " + err);
            return;
        }
        ++n_applied_;
        if (!applied_once_)
            dfplex::log("viewer: first frame drawn");
        applied_once_ = true;
        last_message_.clear();
        map_.on_frame_applied();
        auto missing = map_.take_missing();
        if (!missing.empty())
            src_->request_textures(missing);
        if (auto p = src_->take_prompt(); !p.empty())
            prompt_ = p;
        if (!prompt_.empty())
            draw_prompt();
        else if (auto b = src_->banner(); !b.empty())
            draw_banner(b);
        chat_.draw();
    }

    void feed(std::set<df::interface_key> *keys) override {
        if (chat_.is_open()) { // typing a chat line: nothing goes to the host's DF
            std::string line;
            auto r = chat_.feed(*keys, line);
            if (r == ChatEntry::Result::Send)
                src_->send_chat(proto::CHAT_LINE, line);
            if (r != ChatEntry::Result::Typing)
                src_->send_chat(proto::CHAT_CLOSED, "");
            enabler->mouse_lbut = enabler->mouse_rbut = enabler->mouse_mbut = 0;
            enabler->last_text_input[0] = 0;
            return;
        }
        if (!prompt_.empty()) { // our own leave prompt: Enter leaves, anything else stays
            if (keys->count(df::interface_key::SELECT)) {
                dfplex::log("viewer: leaving (prompt)");
                DFHack::Screen::dismiss(this);
            } else if (keys->count(df::interface_key::LEAVESCREEN) || !keys->empty()) {
                prompt_.clear();
            }
            enabler->mouse_lbut = enabler->mouse_rbut = enabler->mouse_mbut = 0;
            return;
        }
        // Ctrl-T (DF's CUSTOM_CTRL_T): the chat box, opened within this same input event so the
        // keys typed right after it go into the box, not into the host's game
        if (keys->count(df::interface_key::CUSTOM_CTRL_T) && src_->host_has_chat()) {
            std::string err;
            open_chat(err);
            return;
        }
        if (src_->forward_input(keys))
            return;
        if (keys->count(df::interface_key::LEAVESCREEN))
            DFHack::Screen::dismiss(this);
    }

    bool open_chat(std::string &err) {
        if (!src_->host_has_chat()) {
            err = "not connected, or the host's dfplex has no chat";
            return false;
        }
        if (!chat_.is_open()) {
            chat_.open();
            src_->send_chat(proto::CHAT_OPENED, "");
        }
        return true;
    }
    bool say(const std::string &text, std::string &err) {
        if (!src_->host_has_chat()) {
            err = "not connected, or the host's dfplex has no chat";
            return false;
        }
        src_->send_chat(proto::CHAT_LINE, text.substr(0, kMaxChatLength));
        return true;
    }

    std::string stats() const {
        return std::to_string(map_.size()) + " textures mapped, " + std::to_string(map_.replaced()) +
               " replaced; renders " + std::to_string(n_render_) + ", applied " + std::to_string(n_applied_) +
               ", layout skips " + std::to_string(n_layout_skip_) + ", apply errors " + std::to_string(n_apply_err_) +
               (last_err_.empty() ? "" : " (" + last_err_ + ")");
    }

private:
    // The host renders this player's view at the host's grid size and zoom, so this DF must use
    // the same: resize the window / set the zoom to match. Returns true once they match.
    bool match_layout(const std::vector<uint8_t> &f) {
        frame::Header h;
        std::memcpy(&h, f.data(), sizeof(h));
        auto now = std::chrono::steady_clock::now();
        if (src_->host_adapts_layout()) {
            // The host renders this player at this window's size; frames of another size are
            // from before a resize -- skip them until the host catches up.
            if (h.dimx != gps->dimx || h.dimy != gps->dimy || h.tile_pixel_x != gps->tile_pixel_x ||
                h.tile_pixel_y != gps->tile_pixel_y || h.screen_pixel_x != gps->screen_pixel_x ||
                h.screen_pixel_y != gps->screen_pixel_y) {
                if (mismatch_since_ == std::chrono::steady_clock::time_point{})
                    mismatch_since_ = now;
                if (now - mismatch_since_ > std::chrono::seconds(3))
                    message("dfplex: waiting for the host to draw at your window size (" +
                            std::to_string(gps->dimx) + "x" + std::to_string(gps->dimy) + ") ...");
                return false;
            }
            mismatch_since_ = {};
            if (h.viewport_zoom_factor != gps->viewport_zoom_factor) {
                window::set_zoom(h.viewport_zoom_factor); // the host keeps this player's zoom
                restore_pending_ = true;
                return false;
            }
            return true;
        }
        if (h.tile_pixel_x != gps->tile_pixel_x || h.tile_pixel_y != gps->tile_pixel_y) {
            message("dfplex: your interface scale differs from the host's (host tiles " +
                    std::to_string(h.tile_pixel_x) + "x" + std::to_string(h.tile_pixel_y) + " px, yours " +
                    std::to_string(gps->tile_pixel_x) + "x" + std::to_string(gps->tile_pixel_y) +
                    " px). Match it in Settings > Video and rejoin.");
            return false;
        }
        if (h.dimx != gps->dimx || h.dimy != gps->dimy) {
            if (now - last_resize_ > std::chrono::seconds(2)) {
                window::request_size(h.screen_pixel_x, h.screen_pixel_y);
                last_resize_ = now;
            }
            message("dfplex: matching the host's window size (" + std::to_string(h.screen_pixel_x) + "x" +
                    std::to_string(h.screen_pixel_y) + ") ...");
            return false;
        }
        if (h.viewport_zoom_factor != gps->viewport_zoom_factor) {
            window::set_zoom(h.viewport_zoom_factor);
            message("dfplex: matching the host's zoom ...");
            return false;
        }
        return true;
    }

    // A small box over the frame: the host's notice and the choice.
    void draw_prompt() {
        const std::string choice = "Enter: leave the game    Esc: stay";
        int w = int(std::max(prompt_.size(), choice.size())) + 4;
        int x = std::max(0, (gps->dimx - w) / 2), y = std::max(0, gps->dimy / 2 - 3);
        DFHack::Screen::Pen bg(' ', DFHack::COLOR_WHITE, DFHack::COLOR_BLACK);
        DFHack::Screen::Pen hi(' ', DFHack::COLOR_YELLOW, DFHack::COLOR_BLACK);
        for (int row = 0; row < 5; ++row)
            DFHack::Screen::fillRect(bg, x, y + row, x + w - 1, y + row);
        DFHack::Screen::paintString(bg, x + 2, y + 1, prompt_);
        DFHack::Screen::paintString(hi, x + 2, y + 3, choice);
    }

    // One line in a box near the top, over the frame.
    void draw_banner(const std::string &text) {
        int w = int(text.size()) + 4;
        int x = std::max(0, (gps->dimx - w) / 2), y = std::min(4, gps->dimy - 3);
        DFHack::Screen::Pen bg(' ', DFHack::COLOR_YELLOW, DFHack::COLOR_BLACK);
        for (int row = 0; row < 3; ++row)
            DFHack::Screen::fillRect(bg, x, y + row, x + w - 1, y + row);
        DFHack::Screen::paintString(bg, x + 2, y + 1, text);
    }

    void message(const std::string &text) {
        if (text != last_message_)
            dfplex::log("viewer: showing \"" + text + "\"");
        last_message_ = text;
        DFHack::Screen::clear();
        DFHack::Screen::Pen pen(' ', DFHack::COLOR_WHITE, DFHack::COLOR_BLACK);
        DFHack::Screen::paintString(pen, 2, 2, text);
        DFHack::Screen::paintString(pen, 2, 4, "Esc: close viewer");
    }

    std::shared_ptr<Source> src_;
    textures::Map map_;
    SavedGps saved_;
    bool initialized_ = false;
    std::chrono::steady_clock::time_point last_resize_{};
    std::chrono::steady_clock::time_point mismatch_since_{}; // frames of another size since
    bool restore_pending_ = false;
    uint64_t alive_ = kAlive;
    bool logged_dismissed_render_ = false;
    bool applied_once_ = false;
    uint64_t n_render_ = 0, n_applied_ = 0, n_layout_skip_ = 0, n_apply_err_ = 0; // diagnostics
    std::string last_err_;
    std::string prompt_; // leave prompt from the host, shown over the frame until answered
    uint32_t session_ = 0; // source's connection count at the last render
    ChatEntry chat_;
    std::string last_message_; // last text message() showed (logged on change)
};

} // namespace

bool show(std::shared_ptr<Source> source, DFHack::Plugin *plugin, std::string &err) {
    if (g_screen) {
        err = "a viewer is already open";
        return false;
    }
    if (!DFHack::Screen::show(std::make_unique<ViewerScreen>(std::move(source)), nullptr, plugin)) {
        err = "could not show the viewer screen";
        return false;
    }
    return true;
}

bool is_showing() { return g_screen != nullptr; }

std::string stats() { return g_screen ? g_screen->stats() : std::string(); }

void close() {
    if (g_screen)
        DFHack::Screen::dismiss(g_screen);
}

bool open_chat(std::string &err) {
    if (!g_screen) {
        err = "not connected to a host";
        return false;
    }
    return g_screen->open_chat(err);
}

bool say(const std::string &text, std::string &err) {
    if (!g_screen) {
        err = "not connected to a host";
        return false;
    }
    return g_screen->say(text, err);
}

} // namespace dfplex::viewer
