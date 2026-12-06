#include "net.h" // first: winsock2 before windows.h

#include "host.h"

#include "log.h"

#include "buttons.h"
#include "codec.h"
#include "chatentry.h"
#include "chatscreen.h"
#include "config.h"
#include "frame.h"
#include "gpsconst.h"
#include "hover.h"
#include "popups.h"
#include "hud.h"
#include "pausepolicy.h"
#include "presence.h"
#include "screenset.h"
#include "window.h"
#include "protocol.h"
#include "textures.h"
#include "uistate.h"
#include "uivalid.h"

#include "ColorText.h"
#include "json/json.h"
#include "LuaTools.h"
#include "PluginManager.h"
#include "modules/DFSDL.h"
#include "modules/Gui.h"
#include "modules/World.h"
#include "VTableInterpose.h"

#include "df/enabler.h"
#include "df/gamest.h"
#include "df/minimapst.h"
#include "df/global_objects.h"
#include "df/plotinfost.h"
#include "df/renderer_2d.h"
#include "df/options_context_type.h"
#include "df/options_interfacest.h"
#include "df/graphic.h"
#include "df/graphic_viewportst.h"
#include "df/interface_key.h"
#include "df/world.h"
#include "df/viewscreen.h"
#include "df/viewscreen_dwarfmodest.h"


#include <SDL_surface.h>

#include <algorithm>
#include <array>
#include <map>
#include <set>
#include <cctype>
#include <cstdio>
#ifdef _WIN32
#  include <windows.h>
#else
#  include <dlfcn.h>
#  include <elf.h>
#endif
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>

using df::global::enabler;
using df::global::gps;

namespace dfplex::host {

namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kFrameInterval = std::chrono::milliseconds(33); // ~30 fps cap
constexpr size_t kMaxTexturesPerUpdate = 512;
constexpr size_t kMaxQueuedInputs = 256;
constexpr int32_t kMinZoom = 64, kMaxZoom = 256, kZoomStep = 32; // DF's map zoom range (measured)

// Where a participant's camera is being steered: following someone, or one jump (/goto).
struct Steer {
    int follow = -1; // participant id followed (0 = host); -1: none
    std::string follow_name;
    std::optional<std::array<int32_t, 3>> jump; // center the view on this tile once
    std::array<int32_t, 3> set_at{-30000, -30000, -30000}; // camera as dfplex last left it
};

struct Conn {
    int id = 0;
    std::string name, addr, ip;
    std::string key; // name, lower-cased: identifies the player (rejoin, bans, takeover)
    httplib::ws::WebSocket *ws = nullptr; // valid while the handler runs

    std::mutex mu;
    std::condition_variable cv;
    // simulation thread -> writer
    std::shared_ptr<const std::vector<uint8_t>> frame; // latest raw frame not yet sent
    std::deque<std::string> outbox;                     // encoded control messages
    bool can_send_frame = true;                         // previous frame acknowledged
    bool need_keyframe = false;                         // client lost delta sync
    bool closed = false;
    bool close_after_send = false; // kicked: the writer sends the outbox, then closes
    bool keep_state = true;        // on leaving, park the UI state for a rejoin
    std::string kick_reason;       // why the host closed this connection (logged)
    // reader -> simulation thread
    std::deque<proto::Input> inputs;
    std::deque<std::pair<uint8_t, std::string>> chat_in; // C_CHAT (kind, text)
    std::vector<int64_t> tex_requests;
    // simulation thread only
    bool consts_sent = false;
    // textures this client has: id -> fingerprint of what was sent (to detect DF redrawing a
    // texture in place, e.g. the minimap, or reusing a freed id for something else)
    std::unordered_map<int64_t, uint64_t> sent_tex;
    std::vector<int64_t> recheck_order;
    size_t recheck_pos = 0;
    // per-player view (simulation thread only): this player's own DF UI state, swapped in
    // for their render pass, and their last known mouse state (for hover/drag between events)
    uistate::State ui;
    std::string ui_error;
    struct Mouse {
        int32_t x = -1, y = -1, px = -1, py = -1;
        int8_t tracking = 0, lbut_down = 0, rbut_down = 0, mbut_down = 0;
    } mouse;
    int32_t pin_x = -1, pin_y = -1; // dev: hover held here regardless of their client (-1: off)
    hover::List look; // what is under their mouse (DF's ui_look_list), live during their pass
    Clock::time_point last_pass{};
    std::atomic<int> idle_frames{0}; // consecutive captured frames the writer found unchanged
    bool dirty = false;              // input applied since this player's last render pass
    Clock::time_point active_until{}; // full frame rate until then (DF shows some results of
                                      // input a frame or two later, e.g. a panel's contents)
    uint64_t board_seen = 0; // HUD revision in this player's last frame
    bool typing = false;     // their chat box is open (the HUD shows them more history)
    std::string banner_sent; // host-away banner this client shows (N_BANNER), "" = none
    Steer steer;             // /follow, /goto
    std::string focus; // DF focus string of this player's view, as of their last pass
    presence::Cursor cursor; // last known map cursor (drawn in everyone else's view)
    buttons::Spots buttons;  // where their pause/play buttons were in their last frame
    presence::Intent intent; // what they are dragging out / placing (outlined for everyone else)
    uivalid::Refs refs;     // game objects this player's stashed state refers to (by id)
    std::string last_repair; // panels closed on swap-in because their object was destroyed
    // Textures DF redraws per view (the minimap's camera box): captured during this player's
    // pass, excluded from the generic re-check (which only ever sees the host's version)
    // per-player window (F_LAYOUT clients): their own screen buffers, swapped into gps with
    // their UI state; built on the simulation thread from the layout the client reports
    std::optional<screenset::Layout> wanted_layout; // guarded by mu (set by the reader)
    screenset::Set screens;                         // simulation thread only
    int32_t zoom = 192;                             // this player's map zoom
    std::string layout_error;                       // last screen-set failure (logged once)
    Clock::time_point joined_at = Clock::now();
    // same player's previous connection, being replaced: its UI state passes to this one
    std::weak_ptr<Conn> predecessor;
    // stats
    std::atomic<uint64_t> frames_sent{0}, bytes_sent{0}, tex_changed{0}, passes{0}, captured{0}, identical{0}, inputs_rx{0};
};

// A player who left: their UI state (open menus, camera) waits for them to join again under
// the same name, for up to g_rejoin.
struct Parked {
    int id = 0; // they get their id (and so their color) back
    std::string key, name;
    uistate::State ui;
    uivalid::Refs refs;
    int32_t zoom = 192;
    Clock::time_point since;
};

std::mutex g_mu; // guards g_conns, g_next_id, g_parked's list, g_bans
std::vector<std::shared_ptr<Conn>> g_conns;
std::vector<Parked> g_parked; // UI states are only moved/destroyed on the simulation thread
int g_next_id = 1;
std::vector<std::string> g_bans; // IPs and "name:KEY"
std::chrono::minutes g_rejoin{10};

// simulation thread only
pausepolicy::Arbiter g_pause;
bool g_pause_seen = false;      // pause flag after the last change dfplex accounted for
bool g_feeding_player = false;  // a player's input is being fed (the host's feed hook ignores it)
hud::Board g_board;
bool g_host_typing = false; // the host's chat box is open
Steer g_host_steer;
struct ActivePing {
    presence::Ping p;
    Clock::time_point at;
};
std::vector<ActivePing> g_pings;            // shown for kPingTime
std::optional<presence::Ping> g_last_ping;  // for /goto ping
constexpr auto kPingTime = std::chrono::seconds(10);
DFHack::Plugin *g_plugin = nullptr;

std::unique_ptr<httplib::Server> g_server;
std::thread g_server_thread;
std::atomic<bool> g_running{false};
std::string g_bind;
int g_port = 0;
std::string g_password;
std::string g_host_name = "host"; // config host_name, as players see the host
int g_max_players = 8;

std::vector<std::shared_ptr<Conn>> conns() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_conns;
}

// Host event log: connections, refusals, joins and departures -- the only record the host
// keeps of what a remote client did.
void log_event(const std::string &what) { dfplex::log(what); }

std::string who(const Conn &c) {
    return "'" + c.name + "' (#" + std::to_string(c.id) + ", " + c.addr + ")";
}

std::string lower(std::string s) {
    for (auto &ch : s)
        ch = char(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

// Names are drawn with DF's font (CP437): printable ASCII only, trimmed, at most 24 chars.
std::string clean_name(const std::string &raw) {
    std::string n;
    for (char ch : raw)
        n += (ch >= 0x20 && ch < 0x7f) ? ch : '?';
    auto b = n.find_first_not_of(' '), e = n.find_last_not_of(' ');
    n = b == std::string::npos ? std::string() : n.substr(b, e - b + 1);
    return n.substr(0, 24);
}

bool banned_locked(const std::string &ip, const std::string &key) { // g_mu held
    for (auto &b : g_bans)
        if (b == ip || b == "name:" + key)
            return true;
    return false;
}

// Closes a connection from the host's side, telling the client why. keep_state: park their UI
// state for a rejoin (a takeover by their own new connection) instead of destroying it.
void kick(Conn &c, const std::string &reason, bool keep_state) {
    proto::Writer w(proto::S_REJECT);
    w.str(reason);
    {
        std::lock_guard<std::mutex> lk(c.mu);
        if (c.closed || c.close_after_send)
            return;
        c.kick_reason = reason;
        c.keep_state = keep_state;
        c.outbox.push_back(std::move(w.data()));
        c.close_after_send = true;
    }
    c.cv.notify_one();
}

void push_msg(Conn &c, std::string msg) {
    {
        std::lock_guard<std::mutex> lk(c.mu);
        c.outbox.push_back(std::move(msg));
    }
    c.cv.notify_one();
}

bool send(Conn &c, const std::string &m) {
    c.bytes_sent += m.size();
    return c.ws->send(m.data(), m.size());
}

void writer_loop(std::shared_ptr<Conn> c) {
    std::vector<uint8_t> last, delta;
    uint32_t seq = 0;
    for (;;) {
        std::shared_ptr<const std::vector<uint8_t>> f;
        std::deque<std::string> msgs;
        bool close_now = false;
        {
            std::unique_lock<std::mutex> lk(c->mu);
            c->cv.wait(lk, [&] { return c->closed || !c->outbox.empty() || (c->frame && c->can_send_frame); });
            if (c->closed)
                return;
            msgs.swap(c->outbox);
            close_now = c->close_after_send;
            if (c->need_keyframe) {
                last.clear();
                c->need_keyframe = false;
            }
            if (c->frame && c->can_send_frame) {
                f = std::move(c->frame);
                c->frame.reset();
            }
        }
        for (auto &m : msgs)
            if (!send(*c, m))
                goto broken;
        if (close_now) { // kicked: the rejection is out; the reader closes the socket
            std::lock_guard<std::mutex> lk(c->mu);
            c->closed = true;
            return;
        }
        if (!f)
            continue;
        if (last.size() == f->size() && std::memcmp(last.data(), f->data(), f->size()) == 0) {
            ++c->identical;
            ++c->idle_frames;
            continue; // unchanged: send nothing, still free to send the next one
        }
        c->idle_frames = 0;
        {
            bool is_delta = last.size() == f->size();
            const uint8_t *src = f->data();
            if (is_delta) {
                delta.resize(f->size());
                codec::xor_bytes(delta.data(), f->data(), last.data(), f->size());
                src = delta.data();
            }
            proto::Writer w(proto::S_FRAME);
            w.put(++seq).put(uint8_t(is_delta)).put(uint32_t(f->size()));
            codec::compress_append(src, f->size(), w.data());
            last.assign(f->begin(), f->end());
            {
                std::lock_guard<std::mutex> lk(c->mu);
                c->can_send_frame = false; // wait for C_ACK
            }
            if (!send(*c, w.data()))
                goto broken;
            ++c->frames_sent;
        }
    }
broken:
    std::lock_guard<std::mutex> lk(c->mu);
    c->closed = true;
}

void reject(httplib::ws::WebSocket &ws, const std::string &why) {
    proto::Writer w(proto::S_REJECT);
    w.str(why);
    ws.send(w.data().data(), w.data().size());
    ws.close();
}

void handle(const httplib::Request &req, httplib::ws::WebSocket &ws) {
    const std::string addr = req.remote_addr + ":" + std::to_string(req.remote_port);
    log_event("connection from " + addr);
    ws.set_read_timeout(10);
    std::string msg;
    if (ws.read(msg) != httplib::ws::Binary) {
        log_event(addr + " closed or timed out before saying hello");
        return;
    }
    proto::Reader r(msg);
    std::string name = "?";
    auto refuse = [&](const std::string &why, const std::string &detail = {}) {
        log_event("refused '" + name + "' from " + addr + ": " + why + (detail.empty() ? "" : " [" + detail + "]"));
        reject(ws, why);
    };
    if (r.type() != proto::C_HELLO)
        return refuse("protocol error: expected hello");
    uint16_t version = r.get<uint16_t>();
    int64_t base = r.get<int64_t>();
    int32_t dimx = r.get<int32_t>(), dimy = r.get<int32_t>(), zoom = r.get<int32_t>();
    name = r.str();
    std::string password = r.str();
    if (!r.ok() || version != proto::kVersion)
        return refuse("dfplex version mismatch (host protocol " + std::to_string(proto::kVersion) + ")",
                      "client protocol " + std::to_string(version));
    if (base != textures::base_count())
        return refuse("different Dwarf Fortress version or graphics settings than the host",
                      "client texture base " + std::to_string(base) + ", host " +
                          std::to_string(textures::base_count()));
    // the client adapts its window and zoom to the frames
    if (!g_password.empty() && password != g_password)
        return refuse(password.empty() ? "this host needs a password: dfplex join HOST NAME PASSWORD"
                                       : "wrong password");
    auto c = std::make_shared<Conn>();
    c->ws = &ws;
    c->name = clean_name(name);
    if (c->name.empty())
        c->name = "player";
    c->key = lower(c->name);
    c->addr = addr;
    c->ip = req.remote_addr;
    c->zoom = std::clamp((zoom + 16) / 32 * 32, kMinZoom, kMaxZoom); // start at their own zoom
    if (c->key == "host" || c->key == lower(g_host_name))
        return refuse("the name '" + c->name + "' is the host's; join with another name");
    std::string resumed; // how this player's place was kept, for the log
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (banned_locked(c->ip, c->key))
            return refuse("you are banned from this host", "ban list");
        // The same player connecting again (their client reconnecting, or a second window)
        // replaces their old connection and takes over its UI state.
        std::shared_ptr<Conn> old;
        int active = 0;
        for (auto &other : g_conns) {
            std::lock_guard<std::mutex> lk2(other->mu);
            if (other->closed || other->close_after_send)
                continue;
            if (other->key == c->key)
                old = other;
            else
                ++active;
        }
        if (!old && active >= g_max_players)
            return refuse("the host is full (" + std::to_string(g_max_players) + " players)");
        if (old) {
            c->id = old->id;
            c->predecessor = old;
            resumed = ", replacing their connection from " + old->addr;
        } else if (auto it = std::find_if(g_parked.begin(), g_parked.end(),
                                          [&](const Parked &p) { return p.key == c->key; });
                   it != g_parked.end()) {
            c->id = it->id;
            resumed = ", rejoining";
        } else {
            c->id = g_next_id++;
        }
        g_conns.push_back(c);
        if (old)
            kick(*old, "you joined again from somewhere else; this connection was closed", true);
    }
    log_event(who(*c) + " joined (client grid " + std::to_string(dimx) + "x" + std::to_string(dimy) +
              ", zoom " + std::to_string(zoom) + resumed + ")");
    {
        proto::Writer w(proto::S_WELCOME);
        w.put(proto::kVersion)
            .str("connected to dfplex host as '" + c->name + "'")
            .put(uint32_t(proto::F_LAYOUT | proto::F_CHAT));
        send(*c, w.data());
    }

    std::thread writer(writer_loop, c);
    ws.set_read_timeout(1);
    std::string why = "host stopped hosting";
    while (g_running) {
        auto res = ws.read(msg);
        {
            std::lock_guard<std::mutex> lk(c->mu);
            if (c->closed) {
                why = c->kick_reason.empty() ? "sending to the client failed" : "closed by the host: " + c->kick_reason;
                break;
            }
        }
        if (res == httplib::ws::Timeout)
            continue;
        if (res == httplib::ws::Fail) {
            why = "connection closed by the client or lost";
            break;
        }
        if (res != httplib::ws::Binary || msg.empty())
            continue;
        proto::Reader m(msg);
        switch (m.type()) {
        case proto::C_ACK: {
            m.get<uint32_t>();
            uint8_t need_key = m.get<uint8_t>();
            std::lock_guard<std::mutex> lk(c->mu);
            c->can_send_frame = true;
            if (need_key)
                c->need_keyframe = true;
            c->cv.notify_one();
            break;
        }
        case proto::C_TEXREQ: {
            uint32_t n = m.get<uint32_t>();
            std::lock_guard<std::mutex> lk(c->mu);
            for (uint32_t i = 0; i < n && m.ok() && c->tex_requests.size() < 1u << 20; ++i)
                c->tex_requests.push_back(m.get<int64_t>());
            break;
        }
        case proto::C_LAYOUT: {
            screenset::Layout l;
            l.dimx = m.get<int32_t>();
            l.dimy = m.get<int32_t>();
            l.pixel_x = m.get<int32_t>();
            l.pixel_y = m.get<int32_t>();
            l.tile_x = m.get<int32_t>();
            l.tile_y = m.get<int32_t>();
            if (m.ok()) {
                std::lock_guard<std::mutex> lk(c->mu);
                c->wanted_layout = l;
            }
            break;
        }
        case proto::C_CHAT: {
            uint8_t kind = m.get<uint8_t>();
            std::string text = m.str();
            if (m.ok()) {
                std::lock_guard<std::mutex> lk(c->mu);
                if (c->chat_in.size() < 32)
                    c->chat_in.emplace_back(kind, text.substr(0, kMaxChatLength));
            }
            break;
        }
        case proto::C_INPUT: {
            proto::Input in;
            ++c->inputs_rx;
            if (in.read(m)) {
                std::lock_guard<std::mutex> lk(c->mu);
                if (c->inputs.size() < kMaxQueuedInputs)
                    c->inputs.push_back(std::move(in));
            }
            break;
        }
        default:
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lk(c->mu);
        c->closed = true;
        c->ws = nullptr;
    }
    c->cv.notify_all();
    writer.join();
    auto secs = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - c->joined_at).count();
    log_event(who(*c) + " left: " + why + " after " + std::to_string(secs) + " s (" +
              std::to_string(c->frames_sent.load()) + " frames, " + std::to_string(c->bytes_sent.load() / 1024) +
              " KB sent, " + std::to_string(c->inputs_rx.load()) + " inputs received)");
    // The simulation thread removes the connection (after destroying its UI state with DF's
    // destructor, which must not run on this thread).
}

// ---- the host away from the fortress view -------------------------------------------------

// Why players' views are frozen right now ("" when the host is in the fortress view): their
// frames are rendered inside the host's fortress screen, so a world map, a save or the title
// screen on the host stops them. Shown to players as a banner over their last frame.
std::string host_away_reason() {
    if (!DFHack::World::isFortressMode() || !DFHack::Core::getInstance().isMapLoaded())
        return "The host has no fortress loaded right now; you will be back in when they load one.";
    // a save (autosave, quicksave) is requested now and runs within the next frames, blocking
    // the game -- and this update -- until done: say so before it starts
    if (df::global::plotinfo && df::global::plotinfo->main.autosave_request)
        return "The host is saving the game...";
    auto *top = DFHack::Gui::getDFViewscreen(true);
    if (df::viewscreen_dwarfmodest::_identity.is_direct_instance(top))
        return {};
    auto fs = DFHack::Gui::getFocusStrings(top);
    std::string f = fs.empty() ? std::string() : fs.front();
    if (f.find("world") != std::string::npos)
        return "The host is looking at the world map; your view continues when they are back.";
    if (f.find("save") != std::string::npos || f.find("load") != std::string::npos)
        return "The host is saving the game...";
    return "The host is in another screen (" + f + "); your view continues when they are back.";
}

void send_banner(Conn &c, const std::string &text) {
    if (c.banner_sent == text)
        return;
    c.banner_sent = text;
    proto::Writer w(proto::S_NOTICE);
    w.put(uint8_t(proto::N_BANNER)).str(text);
    push_msg(c, std::move(w.data()));
}

// ---- chat ------------------------------------------------------------------------------

std::vector<hud::Participant> participants();

// The camera steering of participant `id` (0 = host), or null.
Steer *steer_of(int id);
presence::Cursor camera_of(int id, bool &found);

// Ctrl-X: participant `by` marks the tile under their mouse (or the middle of their view).
void make_ping(int by, const std::string &name, const presence::Cursor &cur) {
    presence::Ping p;
    p.by = p.color = by;
    p.name = name;
    if (cur.valid) {
        p.x = cur.x;
        p.y = cur.y;
        p.z = cur.z;
    } else {
        p.x = cur.cam_x + cur.cam_w / 2;
        p.y = cur.cam_y + cur.cam_h / 2;
        p.z = cur.cam_z;
    }
    g_pings.erase(std::remove_if(g_pings.begin(), g_pings.end(), [&](const ActivePing &a) { return a.p.by == by; }),
                  g_pings.end());
    g_pings.push_back({p, Clock::now()});
    g_last_ping = p;
    g_board.announce(name + " marked a spot. /goto ping to look");
}

std::vector<presence::Ping> live_pings(Clock::time_point now) {
    g_pings.erase(std::remove_if(g_pings.begin(), g_pings.end(), [&](const ActivePing &a) { return now - a.at > kPingTime; }),
                  g_pings.end());
    std::vector<presence::Ping> v;
    for (auto &a : g_pings)
        v.push_back(a.p);
    return v;
}

// Centers the live view on a map tile (the live participant's own view size).
void center_camera(int32_t x, int32_t y, int32_t z) {
    auto *vp = gps->main_viewport;
    auto *world = df::global::world;
    if (!vp || !world)
        return;
    int32_t w = vp->dim_x, h = vp->dim_y;
    int32_t nx = std::clamp(x - w / 2, 0, std::max(0, world->map.x_count - w));
    int32_t ny = std::clamp(y - h / 2, 0, std::max(0, world->map.y_count - h));
    int32_t nz = std::clamp(z, 0, std::max(0, world->map.z_count - 1));
    if (nz != *df::global::window_z) {
        df::global::game->minimap.mustmake = 1; // the minimap shows one z-level
        df::global::game->minimap.update = 1;
    }
    *df::global::window_x = nx;
    *df::global::window_y = ny;
    *df::global::window_z = nz;
}

// With participant `self`'s state live: follows / jumps as asked. Following stops when they
// move their camera themselves, or the one followed leaves.
void steer_camera(Steer &s, int self) {
    if (s.follow < 0 && !s.jump)
        return;
    std::array<int32_t, 3> cur{*df::global::window_x, *df::global::window_y, *df::global::window_z};
    if (s.jump) {
        center_camera((*s.jump)[0], (*s.jump)[1], (*s.jump)[2]);
        s.jump.reset();
    } else if (s.set_at[0] != -30000 && cur != s.set_at) {
        g_board.notify(self, "Stopped following " + s.follow_name + " (you moved your view).");
        s.follow = -1;
        return;
    } else {
        bool found = false;
        auto t = camera_of(s.follow, found);
        if (!found || !t.cam_valid) {
            g_board.notify(self, "Stopped following " + s.follow_name + " (they left).");
            s.follow = -1;
            return;
        }
        center_camera(t.cam_x + t.cam_w / 2, t.cam_y + t.cam_h / 2, t.cam_z);
    }
    s.set_at = {*df::global::window_x, *df::global::window_y, *df::global::window_z};
}

// A line typed by participant `from` (simulation thread): chat for everyone, or a /command.
void handle_chat(const hud::Participant &from, std::string text) {
    auto b = text.find_first_not_of(' ');
    if (b == std::string::npos)
        return;
    text = text.substr(b, kMaxChatLength);
    if (text[0] != '/') {
        g_board.say(from, text);
        log_event("chat " + from.name + ": " + text);
        return;
    }
    auto sp = text.find(' ');
    std::string cmd = lower(text.substr(1, sp == std::string::npos ? std::string::npos : sp - 1));
    std::string arg = sp == std::string::npos ? std::string() : text.substr(text.find_first_not_of(' ', sp) == std::string::npos ? text.size() : text.find_first_not_of(' ', sp));
    auto find = [&](const std::string &name) -> std::optional<hud::Participant> {
        for (auto &p : participants())
            if (lower(p.name) == lower(name))
                return p;
        return std::nullopt;
    };
    Steer *steer = steer_of(from.id);
    if (cmd == "who") {
        std::string list;
        for (auto &p : participants())
            list += (list.empty() ? "" : ", ") + p.name + (p.id ? " (#" + std::to_string(p.id) + ")" : "");
        g_board.notify(from.id, "Playing: " + list + ". Pause policy: " + pausepolicy::name(g_pause.policy()) + ".");
    } else if (cmd == "help") {
        g_board.notify(from.id, "Ctrl-T chat, Ctrl-X mark a spot. /who, /follow NAME, /unfollow, /goto NAME, /goto ping");
    } else if (cmd == "follow" && steer) {
        auto t = find(arg);
        if (!t)
            g_board.notify(from.id, "Nobody called '" + arg + "' is playing (/who).");
        else if (t->id == from.id)
            g_board.notify(from.id, "You can't follow yourself.");
        else {
            steer->follow = t->id;
            steer->follow_name = t->name;
            steer->set_at = {-30000, -30000, -30000};
            g_board.notify(from.id, "Following " + t->name + "'s view. Move your view or /unfollow to stop.");
        }
    } else if (cmd == "unfollow" && steer) {
        if (steer->follow >= 0)
            g_board.notify(from.id, "Stopped following " + steer->follow_name + ".");
        steer->follow = -1;
    } else if (cmd == "goto" && steer) {
        if (lower(arg) == "ping") {
            if (g_last_ping)
                steer->jump = std::array<int32_t, 3>{g_last_ping->x, g_last_ping->y, g_last_ping->z};
            else
                g_board.notify(from.id, "Nobody has marked a spot yet (Ctrl-X).");
        } else if (auto t = find(arg)) {
            bool found = false;
            auto c = camera_of(t->id, found);
            if (found && c.cam_valid)
                steer->jump = std::array<int32_t, 3>{c.cam_x + c.cam_w / 2, c.cam_y + c.cam_h / 2, c.cam_z};
        } else {
            g_board.notify(from.id, "/goto NAME or /goto ping");
        }
        steer->follow = -1;
    } else {
        g_board.notify(from.id, "Unknown command /" + cmd + " (/help lists them)");
    }
}

// ---- per-player input ------------------------------------------------------------------

bool blocked_for_players(df::interface_key k) {
    using K = df::interface_key;
    // zoom is global (and reallocates the map viewports, breaking every client's frame size);
    // the world map pushes a screen that everyone would share
    // (Ctrl-X marks a spot instead: dfplex's)
    return k == K::ZOOM_IN || k == K::ZOOM_OUT || k == K::D_WORLD || k == K::CUSTOM_CTRL_X;
}

void remember_mouse(Conn::Mouse &m, const proto::Input &in) {
    m.x = in.mouse_x;
    m.y = in.mouse_y;
    m.px = in.precise_x;
    m.py = in.precise_y;
    m.tracking = in.tracking;
    m.lbut_down = in.lbut_down;
    m.rbut_down = in.rbut_down;
    m.mbut_down = in.mbut_down;
}

void apply_mouse(const Conn::Mouse &m) {
    gps->mouse_x = m.x;
    gps->mouse_y = m.y;
    gps->precise_mouse_x = m.px;
    gps->precise_mouse_y = m.py;
    enabler->tracking_on = m.tracking;
    enabler->mouse_lbut_down = m.lbut_down;
    enabler->mouse_rbut_down = m.rbut_down;
    enabler->mouse_mbut_down = m.mbut_down;
    enabler->mouse_lbut = enabler->mouse_rbut = enabler->mouse_mbut = 0;
}

// Feeds one input event to `screen` the way DF's interfacest::loop() does. Players with their
// own screen set zoom only their own view: dfplex handles their zoom keys (DF's own handler
// would flag the *host's* viewports for reshaping on the main thread).
void feed_input(df::viewscreen *screen, Conn &c, const proto::Input &in) {
    auto &m = c.mouse;
    bool own_zoom = !c.screens.empty();
    for (auto k : in.keys) {
        if (!own_zoom)
            break;
        if (k == int32_t(df::interface_key::ZOOM_IN))
            c.zoom = std::min(kMaxZoom, c.zoom + kZoomStep);
        else if (k == int32_t(df::interface_key::ZOOM_OUT))
            c.zoom = std::max(kMinZoom, c.zoom - kZoomStep);
    }
    remember_mouse(m, in);
    if (c.pin_x >= 0 && !in.lbut && !in.rbut) { // dev: pinned hover (clicks still land where they are)
        m.x = c.pin_x, m.y = c.pin_y, m.tracking = 1;
        m.px = c.pin_x * gps->tile_pixel_x + gps->tile_pixel_x / 2;
        m.py = c.pin_y * gps->tile_pixel_y + gps->tile_pixel_y / 2;
    }
    apply_mouse(m);
    if (std::find(in.keys.begin(), in.keys.end(), int32_t(df::interface_key::CUSTOM_CTRL_X)) != in.keys.end())
        make_ping(c.id, c.name, presence::current(c.id, c.name, c.id));
    enabler->mouse_lbut = in.lbut;
    enabler->mouse_rbut = in.rbut;
    enabler->mouse_mbut = in.mbut;
    enabler->last_text_input.fill(0);
    std::memcpy(enabler->last_text_input.data(), in.text.data(),
                std::min(in.text.size(), enabler->last_text_input.size() - 1));
    std::set<df::interface_key> era;
    for (auto k : in.keys)
        if (!blocked_for_players(df::interface_key(k)))
            era.insert(df::interface_key(k));
    if (!era.empty() || in.lbut || in.rbut || in.mbut || !in.text.empty()) {
        bool was = *df::global::pause_state;
        // the pause and play buttons say what they want (DF's pause button does nothing while
        // the game is paused, so a toggle alone cannot tell "hold it" from "resume")
        auto button = in.lbut ? buttons::hit(c.buttons, in.mouse_x, in.mouse_y) : buttons::Hit::None;
        g_feeding_player = true;
        screen->widgets.feed(&era);
        screen->feed(&era);
        g_feeding_player = false;
        std::string notice;
        if (button != buttons::Hit::None)
            *df::global::pause_state = g_pause.on_button(c.id, c.name, button == buttons::Hit::Pause, was, notice);
        else if (*df::global::pause_state != was) // their pause key
            *df::global::pause_state = g_pause.on_toggle(c.id, c.name, was, notice);
        if (!notice.empty())
            g_board.notify(c.id, notice);
        g_pause_seen = *df::global::pause_state;
    }
    enabler->mouse_lbut = enabler->mouse_rbut = enabler->mouse_mbut = 0;
    enabler->last_text_input[0] = 0;
}

// Host-side input state saved around player passes.
struct HostInputState {
    int32_t mx, my, pmx, pmy;
    int8_t tracking, lbut, rbut, mbut, lbut_down, rbut_down, mbut_down;
    std::array<uint8_t, 32> text;
    int32_t zoom;
    bool reshape;

    void save() {
        mx = gps->mouse_x; my = gps->mouse_y; pmx = gps->precise_mouse_x; pmy = gps->precise_mouse_y;
        tracking = enabler->tracking_on;
        lbut = enabler->mouse_lbut; rbut = enabler->mouse_rbut; mbut = enabler->mouse_mbut;
        lbut_down = enabler->mouse_lbut_down; rbut_down = enabler->mouse_rbut_down;
        mbut_down = enabler->mouse_mbut_down;
        std::memcpy(text.data(), enabler->last_text_input.data(), text.size());
        zoom = gps->viewport_zoom_factor;
        reshape = gps->main_thread_requesting_reshape;
    }
    void restore() {
        gps->mouse_x = mx; gps->mouse_y = my; gps->precise_mouse_x = pmx; gps->precise_mouse_y = pmy;
        enabler->tracking_on = tracking;
        enabler->mouse_lbut = lbut; enabler->mouse_rbut = rbut; enabler->mouse_mbut = mbut;
        enabler->mouse_lbut_down = lbut_down; enabler->mouse_rbut_down = rbut_down;
        enabler->mouse_mbut_down = mbut_down;
        std::memcpy(enabler->last_text_input.data(), text.data(), text.size());
        gps->viewport_zoom_factor = zoom;
        gps->main_thread_requesting_reshape = reshape;
    }
};

// Cheap identity of a texture's current pixels: surface pointer + hash of its raw bytes.
uint64_t fingerprint(int64_t id) {
    if (!enabler || id < 0 || id >= (int64_t)enabler->textures.raws.size())
        return 0;
    auto *surf = static_cast<SDL_Surface *>(enabler->textures.raws[id]);
    if (!surf || !surf->pixels)
        return 0;
    uint64_t x = 1469598103934665603ull ^ reinterpret_cast<uintptr_t>(surf);
    const size_t row = size_t(surf->w) * surf->format->BytesPerPixel;
    for (int y = 0; y < surf->h; ++y) {
        auto *p = static_cast<const uint64_t *>(static_cast<const void *>(
            static_cast<const uint8_t *>(surf->pixels) + size_t(y) * surf->pitch));
        for (size_t i = 0; i < row / 8; ++i)
            x = (x ^ p[i]) * 1099511628211ull;
    }
    return x;
}

std::string texture_message(Conn &c, const std::vector<int64_t> &ids);

// Re-checks a rotating slice of the textures this client has; queues changed ones for resend.
void recheck_textures(Conn &c) {
    constexpr size_t kBudgetBytes = 512 * 1024; // per update tick
    if (c.recheck_order.empty())
        return;
    size_t spent = 0, n = 0;
    std::vector<int64_t> changed;
    const int64_t minimap_copy = presence::minimap_copy_texpos();
    const int64_t own_minimap = uistate::minimap_texpos(c.ui);
    while (spent < kBudgetBytes && n < c.recheck_order.size()) {
        if (c.recheck_pos >= c.recheck_order.size())
            c.recheck_pos = 0;
        int64_t id = c.recheck_order[c.recheck_pos++];
        ++n;
        if (!c.ui.empty() && (id == df::global::game->minimap.texpos || id == minimap_copy || id == own_minimap))
            continue; // per-view texture, sent from this player's own render pass
        auto *surf = static_cast<SDL_Surface *>(enabler->textures.raws[id]);
        spent += surf ? size_t(surf->pitch) * surf->h + 64 : 64;
        uint64_t fp = fingerprint(id);
        if (fp != c.sent_tex[id])
            changed.push_back(id);
    }
    if (!changed.empty()) {
        c.tex_changed += changed.size();
        std::lock_guard<std::mutex> lk(c.mu);
        c.tex_requests.insert(c.tex_requests.end(), changed.begin(), changed.end());
    }
}

void serve_textures(Conn &c) {
    std::vector<int64_t> ids;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        size_t n = std::min(c.tex_requests.size(), kMaxTexturesPerUpdate);
        ids.assign(c.tex_requests.begin(), c.tex_requests.begin() + n);
        c.tex_requests.erase(c.tex_requests.begin(), c.tex_requests.begin() + n);
    }
    if (ids.empty())
        return;
    push_msg(c, texture_message(c, ids));
}

// Encodes the current pixels of `ids` as one S_TEXTURES message, recording what was sent.
std::string texture_message(Conn &c, const std::vector<int64_t> &ids) {
    proto::Writer w(proto::S_TEXTURES);
    w.put(uint32_t(ids.size()));
    std::vector<uint8_t> pixels;
    std::vector<uint32_t> px;
    for (auto id : ids) {
        int tw = 0, th = 0;
        if (!textures::read_rgba(id, tw, th, px)) {
            tw = th = 0;
            px.clear();
        }
        w.put(id).put(int32_t(tw)).put(int32_t(th));
        auto [it, fresh] = c.sent_tex.insert_or_assign(id, fingerprint(id));
        if (fresh)
            c.recheck_order.push_back(id);
        auto *b = reinterpret_cast<const uint8_t *>(px.data());
        pixels.insert(pixels.end(), b, b + px.size() * 4);
    }
    w.put(uint32_t(pixels.size()));
    codec::compress_append(pixels.data(), pixels.size(), w.data(), 6);
    return std::move(w.data());
}

// ---- per-player render passes ----------------------------------------------------------

// DFHack caches focus strings per viewscreen pointer until its next update tick. Every player
// shares the host's viewscreen_dwarfmodest, so after swapping UI states that cache would answer
// for the wrong player (DFHack's overlay uses it to pick which widgets render and take input).
// Gui::clearFocusStringCache is not exported by stock DFHack 53.17-r1 (DFHack PR #6054
// pending), but the Linux libdfhack.so keeps its full symbol table, where it is a local symbol:
// found there when dlsym cannot. Without it, overlays render for the wrong player's menus and
// throw (one error aborts every overlay of that frame: they flicker).
#ifndef _WIN32
// Address of local function `name` in the loaded shared object containing `inside`, from the
// file's .symtab (0 if the object has no symbol table or no such function).
uintptr_t find_local_function(const void *inside, const char *name) {
    Dl_info info{};
    if (!dladdr(inside, &info) || !info.dli_fname || !info.dli_fbase)
        return 0;
    FILE *f = std::fopen(info.dli_fname, "rb");
    if (!f)
        return 0;
    auto read_at = [&](uint64_t off, void *buf, size_t n) {
        return std::fseek(f, long(off), SEEK_SET) == 0 && std::fread(buf, 1, n, f) == n;
    };
    uintptr_t found = 0;
    Elf64_Ehdr eh{};
    if (read_at(0, &eh, sizeof eh) && std::memcmp(eh.e_ident, ELFMAG, SELFMAG) == 0 &&
        eh.e_ident[EI_CLASS] == ELFCLASS64 && eh.e_shentsize == sizeof(Elf64_Shdr)) {
        std::vector<Elf64_Shdr> sh(eh.e_shnum);
        if (read_at(eh.e_shoff, sh.data(), sh.size() * sizeof(Elf64_Shdr))) {
            for (auto &sec : sh) {
                if (sec.sh_type != SHT_SYMTAB || sec.sh_link >= sh.size() || sec.sh_entsize != sizeof(Elf64_Sym))
                    continue;
                auto &strs = sh[sec.sh_link];
                std::vector<char> names(strs.sh_size + 1, 0);
                std::vector<Elf64_Sym> syms(sec.sh_size / sizeof(Elf64_Sym));
                if (!read_at(strs.sh_offset, names.data(), strs.sh_size) ||
                    !read_at(sec.sh_offset, syms.data(), syms.size() * sizeof(Elf64_Sym)))
                    break;
                for (auto &sym : syms)
                    if (ELF64_ST_TYPE(sym.st_info) == STT_FUNC && sym.st_value && sym.st_name < strs.sh_size &&
                        std::strcmp(names.data() + sym.st_name, name) == 0) {
                        found = reinterpret_cast<uintptr_t>(info.dli_fbase) + sym.st_value;
                        break;
                    }
                break;
            }
        }
    }
    std::fclose(f);
    return found;
}
#endif

void clear_focus_cache() {
    using fn_t = void (*)();
#ifdef _WIN32
    static fn_t fn = reinterpret_cast<fn_t>(
        GetProcAddress(GetModuleHandleA("dfhack.dll"), "?clearFocusStringCache@Gui@DFHack@@YAXXZ"));
#else
    static fn_t fn = [] {
        const char *sym = "_ZN6DFHack3Gui21clearFocusStringCacheEv";
        if (auto exported = reinterpret_cast<fn_t>(dlsym(RTLD_DEFAULT, sym)))
            return exported;
        using focus_fn = std::vector<std::string> (*)(df::viewscreen *);
        auto in_dfhack = reinterpret_cast<const void *>(static_cast<focus_fn>(&DFHack::Gui::getFocusStrings));
        auto local = reinterpret_cast<fn_t>(find_local_function(in_dfhack, sym));
        log_event(local ? "DFHack's focus-string cache: found its (unexported) clear function"
                        : "DFHack's focus-string cache cannot be cleared: overlays may follow the wrong player");
        return local;
    }();
#endif
    if (fn)
        fn();
}

presence::Cursor g_host_cursor; // the host's cursor this frame (simulation thread)
buttons::Spots g_host_buttons;  // where the host's pause/play buttons were last drawn
presence::Intent g_host_intent; // ... what the host is dragging out / placing
uivalid::Refs g_host_refs;      // ... and what the host has open (conflict hints)

std::vector<presence::Intent> all_intents() {
    std::vector<presence::Intent> v{g_host_intent};
    for (auto &c : conns())
        if (!c->ui.empty())
            v.push_back(c->intent);
    return v;
}

// Who else has an object open that participant `self` has open ("tester", "stockpile"), if anyone.
struct Conflict {
    std::string names, noun;
    bool plural = false;
    std::string text() const { // "tester also has this stockpile open", or ""
        return names.empty() ? std::string() : names + " also " + (plural ? "have" : "has") + " this " + noun + " open";
    }
};
Conflict conflict_for(int self) {
    struct Who {
        int id;
        std::string name;
        const uivalid::Refs *refs;
    };
    std::vector<Who> all{{0, g_host_name, &g_host_refs}};
    for (auto &c : conns())
        if (!c->ui.empty())
            all.push_back({c->id, c->name, &c->refs});
    auto me = std::find_if(all.begin(), all.end(), [&](const Who &w) { return w.id == self; });
    if (me == all.end())
        return {};
    for (auto &o : uivalid::open_objects(*me->refs)) {
        std::string names;
        for (auto &w : all) {
            if (w.id == self)
                continue;
            for (auto &x : uivalid::open_objects(*w.refs))
                if (x.kind == o.kind && x.id == o.id) {
                    names += (names.empty() ? "" : ", ") + w.name;
                    break;
                }
        }
        if (!names.empty())
            return {names, o.noun, names.find(',') != std::string::npos};
    }
    return {};
}

Steer *steer_of(int id) {
    if (id == 0)
        return &g_host_steer;
    for (auto &c : conns())
        if (c->id == id)
            return &c->steer;
    return nullptr;
}

presence::Cursor camera_of(int id, bool &found) {
    found = false;
    if (id == 0) {
        found = g_host_cursor.cam_valid;
        return g_host_cursor;
    }
    for (auto &c : conns())
        if (c->id == id && !c->ui.empty()) {
            found = true;
            return c->cursor;
        }
    return {};
}

// Everyone in the game, for the HUD: the host, then players with their own view.
std::vector<hud::Participant> participants();
std::vector<presence::Cursor> g_fake_cursors; // dev: injected participants (`dfplex fake-cursor`)


// Destroys a UI state with DF's destructor (simulation thread / core held).
void drop_ui(uistate::State &ui) {
    if (ui.empty())
        return;
    std::string err;
    if (!uistate::destroy(ui, err))
        ui.mi.reset(); // cannot run DF's destructor: leak the heap objects rather than crash
}

void drop_ui(Conn &c) {
    hover::release(c.look);
    c.screens.destroy();
    drop_ui(c.ui);
}

// Forgets every kept place (simulation thread / core held).
void drop_parked() {
    std::vector<Parked> all;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        all.swap(g_parked);
    }
    for (auto &p : all)
        drop_ui(p.ui);
}

// Is a pass worth doing for this player now? (queued input, or the writer wants a frame)
bool wants_pass(Conn &c, Clock::time_point now) {
    std::lock_guard<std::mutex> lk(c.mu);
    if (c.closed || c.ui.empty())
        return false;
    if ((c.dirty || c.board_seen != g_board.revision()) && c.can_send_frame && !c.frame)
        return true; // show the result of input (or a new HUD line) right away
    // Paused game, no input and nothing changed lately: this player's view is static, so an
    // extra full render ~30 times a second is wasted work. Re-check twice a second instead.
    auto interval = kFrameInterval;
    if (*df::global::pause_state && c.idle_frames >= 2 && now >= c.active_until)
        interval = std::chrono::milliseconds(500);
    return c.can_send_frame && !c.frame && now - c.last_pass >= interval;
}

// DF's options menu (Esc at the top level, or the gear button) saves, quits, retires or
// abandons the *host's* game and edits the host's settings and key bindings -- players must
// not reach it (a player's "quit" once shut the host down). Only its help guide is allowed.
// Call with the player's state live, right after each fed input, so no later input in the
// same batch can click anything in the menu. The client is told, and offers to leave.
void block_host_only_menus(Conn &c) {
    auto &opt = df::global::game->main_interface.options;
    if (!opt.open || opt.context == df::options_context_type::MAIN_DWARF_HELP)
        return;
    log_event(who(c) + " tried to open the options menu (context " + std::to_string(int(opt.context)) +
              "); blocked");
    opt.open = false;
    opt.context = df::options_context_type::NONE;
    opt.fort_retirement_confirm = opt.fort_abandon_confirm = opt.fort_quit_without_saving_confirm = false;
    proto::Writer w(proto::S_NOTICE);
    w.put(uint8_t(proto::N_LEAVE_PROMPT))
        .str("The options menu (save, settings, quit) belongs to the host.");
    push_msg(c, std::move(w.data()));
}

// ---- when may a player's screen set be live outside render_things? ----------------------
// DF's main thread displays frames concurrently with the simulation thread's logic passes
// (which run plugin_onupdate) and reads gps while doing so -- after every render command, even
// when the simulation thread did not render (ENABLERFLAG_RENDER unset). Input must be fed from
// plugin_onupdate (DF ignores input fed inside render_things). So the display is fenced with
// g_display_mu: hooks on the renderer take it right before display() (tidy_tile_cache(), which
// do_frame calls just before) and release it at the present right after (render()); the
// simulation thread holds it while a player's screen set is swapped into gps. Neither side
// waits for the other while holding it. Viewport reshapes (just before tidy_tile_cache) only
// happen when main_thread_requesting_reshape is set -- and only the simulation thread sets it,
// so swapping is skipped while it is. A host window resize can still reallocate gps meanwhile;
// Set::hijacked() catches that.
std::timed_mutex g_display_mu;
bool g_display_locked = false;     // main thread holds g_display_mu (main thread only)
std::atomic<int> g_in_renderer_hooks{0};

struct renderer_display_hook : df::renderer_2d {
    typedef df::renderer_2d interpose_base;
    DEFINE_VMETHOD_INTERPOSE(void, tidy_tile_cache, ()) { // display() follows
        ++g_in_renderer_hooks;
        if (!g_display_locked) {
            g_display_mu.lock();
            g_display_locked = true;
        }
        INTERPOSE_NEXT(tidy_tile_cache)();
        --g_in_renderer_hooks;
    }
    DEFINE_VMETHOD_INTERPOSE(void, render, ()) { // the present: display() is done
        ++g_in_renderer_hooks;
        if (g_display_locked) {
            g_display_locked = false;
            g_display_mu.unlock();
        }
        INTERPOSE_NEXT(render)();
        --g_in_renderer_hooks;
    }
};
IMPLEMENT_VMETHOD_INTERPOSE(renderer_display_hook, tidy_tile_cache);
IMPLEMENT_VMETHOD_INTERPOSE(renderer_display_hook, render);

// DFHack's overlay plugin lays its widgets out for the window size it sees in its own
// plugin_onupdate -- the host's. While a player of another size is live, lay them out for that
// size (for their render and for hit-testing their clicks), and back for the host afterwards.
// Same as overlay.lua's reposition_widgets(), minus its request for a full redraw of the next
// frame (which, twice per player pass, would make DF redraw everything all the time).
constexpr const char *kRelayoutLua = R"(
local ov = require('plugins.overlay')
local gui = require('gui')
local full = gui.ViewRect{rect=gui.mkdims_wh(0, 0, dfhack.screen.getWindowSize())}
local scaled = gui.ViewRect{rect=gui.get_interface_rect()}
for _, entry in pairs(ov.get_state().db) do
    local w = entry.widget
    w:updateLayout(w.fullscreen and full or scaled)
end
)";

// DFHack's overlay plugin and the compiled relayout chunk, both set up by
// prepare_overlay_relayout() in command context. Never look plugins up from a render pass:
// that takes DFHack's plugin-list lock, which `unload`/`load` hold while they wait for the
// simulation thread -- a deadlock, the game frozen for good. (DFHack never deletes its
// Plugin objects, so the pointer stays valid across overlay reloads.)
DFHack::Plugin *g_overlay_plugin = nullptr;
int g_relayout_ref = LUA_NOREF; // in the Lua registry; LUA_REFNIL: could not compile

// Command context (core suspended, plugin-list lock free to take).
void prepare_overlay_relayout() {
    auto &core = DFHack::Core::getInstance();
    g_overlay_plugin = core.getPluginManager()->getPluginByName("overlay");
    lua_State *L = core.getLuaState();
    DFHack::Lua::StackUnwinder top(L);
    // the overlay's Lua module: its first require looks the plugin up too
    if (luaL_loadstring(L, "require('plugins.overlay')") == LUA_OK)
        DFHack::Lua::SafeCall(core.getConsole(), L, 0, 0);
    else
        lua_pop(L, 1);
    if (g_relayout_ref != LUA_NOREF)
        return;
    if (luaL_loadstring(L, kRelayoutLua) != LUA_OK) {
        log_event(std::string("overlay relayout: ") + lua_tostring(L, -1));
        g_relayout_ref = LUA_REFNIL;
        return;
    }
    g_relayout_ref = luaL_ref(L, LUA_REGISTRYINDEX);
}

void relayout_overlays() {
    if (!g_overlay_plugin || !g_overlay_plugin->is_enabled() || g_relayout_ref == LUA_NOREF ||
        g_relayout_ref == LUA_REFNIL)
        return;
    auto &core = DFHack::Core::getInstance();
    lua_State *L = core.getLuaState();
    DFHack::Lua::StackUnwinder top(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, g_relayout_ref);
    DFHack::Lua::SafeCall(core.getConsole(), L, 0, 0);
}

// Makes a player's screen set live (or not), re-laying-out DFHack's overlays when their size
// differs from the host's. Returns whether a set was swapped.
bool swap_screens(Conn &c) {
    if (c.screens.empty())
        return false;
    int32_t before_x = gps->dimx, before_y = gps->dimy;
    c.screens.exchange();
    if (gps->dimx != before_x || gps->dimy != before_y)
        relayout_overlays();
    return true;
}

// (Re)builds a player's screen set when their reported window changes.
void maintain_screens(Conn &c) {
    std::optional<screenset::Layout> want;
    {
        std::lock_guard<std::mutex> lk(c.mu);
        want = c.wanted_layout;
    }
    if (!want || c.ui.empty() || (!c.screens.empty() && c.screens.layout() == *want))
        return;
    std::string err;
    if (c.screens.create(*want, c.zoom, err)) {
        c.layout_error.clear();
        log_event(who(c) + " has their own screen: " + want->str() + ", zoom " + std::to_string(c.zoom));
    } else if (err != c.layout_error) {
        c.layout_error = err;
        log_event(who(c) + ": cannot give them their own screen size (" + err + "); they see the host's");
    }
}

// Pop-ups the game added to the host's queue go to every player, including players whose
// place is kept for a rejoin (simulation thread, host's state live; every frame, so that a
// new player's copy of the queue and what counts as new agree).
void share_popups(const std::vector<std::shared_ptr<Conn>> &cs) {
    std::vector<popups::Own *> lists;
    for (auto &c : cs)
        if (!c->ui.empty())
            lists.push_back(&c->ui.popups);
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto &p : g_parked)
        lists.push_back(&p.ui.popups);
    if (popups::share_new(lists) > 0)
        for (auto &c : cs)
            c->dirty = true; // show it now, even in a paused game
}

// Applies each player's queued input to their own UI state. Runs from plugin_onupdate, between
// DF frames -- DF ignores input fed to the fortress screen while it is inside render_things().
void apply_player_inputs() {
    auto *dm = virtual_cast<df::viewscreen_dwarfmodest>(DFHack::Gui::getDFViewscreen(true));
    if (!dm)
        return; // host is on another DF screen (world map, saving...); keep the input queued
    bool screens_waiting = false; // a player with their own screen set has input queued
    for (auto &c : conns()) {
        std::lock_guard<std::mutex> lk(c->mu);
        if (!c->ui.empty() && !c->screens.empty() && !c->closed && !c->inputs.empty())
            screens_waiting = true;
    }
    // fence DF's display while any player's screen set is swapped in (see g_display_mu)
    std::unique_lock<std::timed_mutex> display_fence(g_display_mu, std::defer_lock);
    bool gps_free = false;
    if (screens_waiting && !gps->main_thread_requesting_reshape)
        gps_free = display_fence.try_lock_for(std::chrono::milliseconds(25));
    std::vector<std::pair<std::shared_ptr<Conn>, std::deque<proto::Input>>> work;
    for (auto &c : conns()) {
        if (c->ui.empty())
            continue;
        std::lock_guard<std::mutex> lk(c->mu);
        if (c->closed || c->inputs.empty())
            continue;
        if (!c->screens.empty() && !gps_free)
            continue; // keep it queued: DF is displaying (or reshaping) right now
        work.emplace_back(c, std::move(c->inputs));
        c->inputs.clear();
    }
    if (work.empty())
        return;
    HostInputState host_input;
    host_input.save();
    for (auto &[c, in] : work) {
        uivalid::Refs host_refs;
        uivalid::capture(host_refs);
        uistate::exchange(c->ui);
        bool own_screen = swap_screens(*c); // gps is this player's: their window, zoom, buffers
        clear_focus_cache();
        if (auto fixed = uivalid::repair(c->refs); !fixed.empty())
            c->last_repair = fixed;
        steer_camera(c->steer, c->id); // clicks hit what they see
        for (auto &i : in) {
            feed_input(dm, *c, i);
            block_host_only_menus(*c);
        }
        apply_mouse(c->mouse);
        c->cursor = presence::current(c->id, c->name, c->id);
        c->intent = presence::current_intent(c->cursor);
        {
            auto fs = DFHack::Gui::getFocusStrings(dm);
            c->focus = fs.empty() ? std::string() : fs.front();
        }
        if (!own_screen)
            gps->viewport_zoom_factor = host_input.zoom; // players cannot change the shared zoom
        gps->main_thread_requesting_reshape = host_input.reshape;
        uivalid::capture(c->refs);
        if (own_screen) {
            if (c->screens.hijacked()) {
                c->screens.recover_from_hijack();
                relayout_overlays();
                log_event(who(*c) + ": host window resized during their input; rebuilding their screen");
            } else {
                swap_screens(*c);
            }
        }
        uistate::exchange(c->ui);
        clear_focus_cache();
        uivalid::repair(host_refs);
        if (!c->screens.empty() && c->zoom != c->screens.zoom())
            c->screens.set_zoom(c->zoom);
        c->dirty = true;
        c->active_until = Clock::now() + std::chrono::seconds(1);
    }
    host_input.restore();
}

// Called from our viewscreen_dwarfmodest::render interpose, inside DF's render_things() while
// the host's own UI state is live and DF's main thread is blocked: renders every remote player's
// own view with their own UI state, and captures it.
int g_dump_viewport = 0;          // frames left to dump in (dev)
int g_dump_mouse_x = -1, g_dump_mouse_y = -1; // players' mouse during those frames (-1: their own)
std::set<int> g_dumped_viewports; // participants dumped this time

// Each distinct tile in some of the live view's layers: count and view-tile bounding box.
void dump_viewport(const std::string &who) {
    auto *vp = gps->main_viewport;
    if (!vp)
        return;
    auto layer = [&](const char *name, const int32_t *a, int w, int h) {
        if (!a)
            return std::string();
        std::map<int32_t, std::array<int, 5>> seen; // texpos -> count, x1, y1, x2, y2
        for (int x = 0; x < w; ++x)
            for (int y = 0; y < h; ++y) {
                int32_t v = a[x * h + y];
                if (!v)
                    continue;
                auto [it, fresh] = seen.try_emplace(v, std::array<int, 5>{0, x, y, x, y});
                auto &c = it->second;
                ++c[0];
                c[1] = std::min(c[1], x), c[2] = std::min(c[2], y), c[3] = std::max(c[3], x), c[4] = std::max(c[4], y);
            }
        std::string s = std::string(" | ") + name + ":";
        int n = 0;
        for (auto &[tp, c] : seen) {
            if (++n > 40) {
                s += " ...";
                break;
            }
            s += " " + std::to_string(tp) + ":n" + std::to_string(c[0]) + "@" + std::to_string(c[1]) + "," +
                 std::to_string(c[2]) + "-" + std::to_string(c[3]) + "," + std::to_string(c[4]);
        }
        return s;
    };
    auto *r = df::global::selection_rect;
    std::string s = who + " view " + std::to_string(vp->dim_x) + "x" + std::to_string(vp->dim_y) + " cam " +
                    std::to_string(*df::global::window_x) + "," + std::to_string(*df::global::window_y) + " mouse " +
                    std::to_string(gps->mouse_x) + "," + std::to_string(gps->mouse_y) + " selection " +
                    (r ? std::to_string(r->start_x) + "," + std::to_string(r->start_y) : std::string("?"));
    s += layer("designation", vp->screentexpos_designation, vp->dim_x, vp->dim_y);
    s += layer("interface", vp->screentexpos_interface, vp->dim_x, vp->dim_y);
    s += layer("signpost", vp->screentexpos_signpost, vp->dim_x, vp->dim_y);
    s += layer("building_two", vp->screentexpos_building_two, vp->dim_x, vp->dim_y);
    log_event(s);
}

template <class RenderNext>
void render_player_passes(df::viewscreen_dwarfmodest *dm, uint32_t curtick, RenderNext &&render_next) {
    auto now = Clock::now();
    std::vector<std::shared_ptr<Conn>> todo;
    for (auto &c : conns())
        if (wants_pass(*c, now))
            todo.push_back(c);
    if (todo.empty())
        return;

    HostInputState host_input;
    host_input.save();
    bool looked = false; // DF's look function ran for someone: world.viewport is theirs
    // everyone's cursor, for drawing in each other's views (players' are updated in their pass)
    auto all_cursors = [&] {
        std::vector<presence::Cursor> v{g_host_cursor};
        v.insert(v.end(), g_fake_cursors.begin(), g_fake_cursors.end());
        for (auto &c : conns())
            if (!c->ui.empty())
                v.push_back(c->cursor);
        return v;
    };
    for (auto &c : todo) {
        bool want_frame;
        {
            std::lock_guard<std::mutex> lk(c->mu);
            want_frame = c->can_send_frame && !c->frame;
        }
        uivalid::Refs host_refs;
        uivalid::capture(host_refs); // host state is live and valid here
        uistate::exchange(c->ui);    // this player's UI is live now; the host's is stashed in c->ui
        bool own_screen = swap_screens(*c); // ... and their own screen (main thread blocked here)
        clear_focus_cache();
        // objects destroyed while this player's state was stashed: close those panels first
        if (auto fixed = uivalid::repair(c->refs); !fixed.empty())
            c->last_repair = fixed;
        apply_mouse(c->mouse); // for hover highlighting in the render
        hover::swap(c->look);  // their hover list is live (the host's waits in c->look)
        steer_camera(c->steer, c->id);
        c->cursor = presence::current(c->id, c->name, c->id);
        c->intent = presence::current_intent(c->cursor);
        {
            auto fs = DFHack::Gui::getFocusStrings(dm);
            c->focus = fs.empty() ? std::string() : fs.front();
        }
        if (want_frame) {
            // DF repaints every interface element it shows each frame, but erases what it
            // painted the frame before using memory kept in the (shared) fortress screen --
            // the host's. Start each player's frame from a clean interface instead.
            if (own_screen)
                c->screens.clear_interface();
            if (g_dump_viewport > 0 && g_dump_mouse_x >= 0) {
                gps->mouse_x = g_dump_mouse_x;
                gps->mouse_y = g_dump_mouse_y;
                gps->precise_mouse_x = g_dump_mouse_x * gps->tile_pixel_x + gps->tile_pixel_x / 2;
                gps->precise_mouse_y = g_dump_mouse_y * gps->tile_pixel_y + gps->tile_pixel_y / 2;
                enabler->tracking_on = 1;
            }
            looked |= hover::update(); // the hover box: what is under their mouse
            render_next(curtick);
            dm->widgets.render(curtick);
            if (g_dump_viewport > 0 && g_dumped_viewports.insert(c->id).second)
                dump_viewport(who(*c));
            presence::draw_others(all_cursors(), c->id);
            presence::draw_minimap_boxes(all_cursors(), c->id);
            presence::draw_intents(all_intents(), c->id);
            presence::draw_pings(live_pings(now));
            const bool paused = *df::global::pause_state;
            c->buttons = buttons::draw(g_pause.wants_pause(c->id, paused), !paused);
            const Conflict conflict = conflict_for(c->id);
            presence::mark_shared_panel(conflict.names, conflict.plural);
            g_board.draw(participants(), g_pause.describe(paused), conflict.text(), c->id, c->typing, now);
            c->board_seen = g_board.revision();
            int64_t mm = presence::finish_minimap(false);
            auto f = std::make_shared<std::vector<uint8_t>>();
            frame::capture(*f);
            ++c->captured;
            // the minimap (DF's, or the copy with everyone else's boxes) shows this player's
            // camera box; send it if it changed (ahead of the frame: the writer sends queued
            // messages before frames)
            std::string mm_msg;
            if (mm > 0) {
                auto it = c->sent_tex.find(mm);
                if (it != c->sent_tex.end() && it->second != fingerprint(mm))
                    mm_msg = texture_message(*c, {mm});
            }
            {
                std::lock_guard<std::mutex> lk(c->mu);
                if (!mm_msg.empty())
                    c->outbox.push_back(std::move(mm_msg));
                c->frame = std::move(f);
            }
            c->cv.notify_one();
            c->last_pass = now;
            c->dirty = false;
        }
        if (!own_screen)
            gps->viewport_zoom_factor = host_input.zoom; // players cannot change the shared zoom
        gps->main_thread_requesting_reshape = host_input.reshape;
        uivalid::capture(c->refs); // player state is live and valid here
        hover::swap(c->look);      // the host's hover list is live again
        if (own_screen) {
            swap_screens(*c);
            if (want_frame)
                c->screens.frame_done();
        }
        uistate::exchange(c->ui);  // host live again
        clear_focus_cache();
        uivalid::repair(host_refs); // this player may have destroyed something the host had open
        ++c->passes;
    }
    host_input.restore();
    if (looked)
        hover::restore_map_view();
}

bool g_in_pass = false;

struct dwarfmode_hook : df::viewscreen_dwarfmodest {
    typedef df::viewscreen_dwarfmodest interpose_base;
    DEFINE_VMETHOD_INTERPOSE(void, render, (uint32_t curtick)) {
        bool passes = !g_in_pass && g_running;
        if (passes) {
            g_in_pass = true;
            g_host_cursor = presence::current(0, g_host_name, 0);
            g_host_intent = presence::current_intent(g_host_cursor);
            uivalid::capture(g_host_refs);
            // INTERPOSE_NEXT continues down the chain (DFHack's overlay, then DF), so each
            // player's frame includes DFHack's overlays like the host's does.
            render_player_passes(this, curtick, [this](uint32_t t) { INTERPOSE_NEXT(render)(t); });
            g_in_pass = false;
        }
        INTERPOSE_NEXT(render)(curtick);
        if (passes && g_dump_viewport > 0) {
            if (g_dumped_viewports.insert(0).second) {
                dump_viewport("host");
                log_event("intents:" + presence::describe_intents(all_intents()));
            }
            if (--g_dump_viewport == 0)
                g_dumped_viewports.clear();
        }
        if (passes) { // the host sees everyone else's cursor too
            std::vector<presence::Cursor> v = g_fake_cursors;
            for (auto &c : conns())
                if (!c->ui.empty())
                    v.push_back(c->cursor);
            presence::draw_others(v, 0);
            presence::draw_minimap_boxes(v, 0);
            presence::draw_intents(all_intents(), 0);
            presence::draw_pings(live_pings(Clock::now()));
            const bool paused = *df::global::pause_state;
            g_host_buttons = buttons::draw(g_pause.wants_pause(0, paused), !paused);
            const Conflict conflict = conflict_for(0);
            presence::mark_shared_panel(conflict.names, conflict.plural);
            if (!v.empty() || !conns().empty())
                g_board.draw(participants(), g_pause.describe(paused), conflict.text(), 0, g_host_typing, Clock::now());
            presence::finish_minimap(true);
        }
    }
    // DF stops the game while the live interface has its options screen open -- the host's,
    // whose state is live while the game runs. A player's help screen (their own state) never
    // stops anyone; with players connected the host's help guide does not either: it is
    // hidden from DF while the game itself advances.
    DEFINE_VMETHOD_INTERPOSE(void, logic, ()) {
        auto &opt = df::global::game->main_interface.options;
        bool hide = g_running && opt.open && opt.context == df::options_context_type::MAIN_DWARF_HELP &&
                    !conns().empty();
        if (hide)
            opt.open = false;
        INTERPOSE_NEXT(logic)();
        if (hide && opt.context == df::options_context_type::MAIN_DWARF_HELP)
            opt.open = true;
    }
    // The host's own input: DF toggles the pause flag inside feed (key or pause button).
    DEFINE_VMETHOD_INTERPOSE(void, feed, (std::set<df::interface_key> * input)) {
        if (g_feeding_player || !g_running) {
            INTERPOSE_NEXT(feed)(input);
            return;
        }
        if (input->count(df::interface_key::CUSTOM_CTRL_X)) { // Ctrl-X: mark a spot
            make_ping(0, g_host_name, presence::current(0, g_host_name, 0));
            return;
        }
        if (input->count(df::interface_key::CUSTOM_CTRL_T)) { // Ctrl-T: the host's chat box
            std::string err;
            if (open_chat(g_plugin, err))
                return;
        }
        bool was = *df::global::pause_state;
        auto button = enabler->mouse_lbut ? buttons::hit(g_host_buttons, gps->mouse_x, gps->mouse_y)
                                          : buttons::Hit::None;
        INTERPOSE_NEXT(feed)(input);
        std::string notice;
        if (button != buttons::Hit::None)
            *df::global::pause_state = g_pause.on_button(0, g_host_name, button == buttons::Hit::Pause, was, notice);
        else if (*df::global::pause_state != was)
            *df::global::pause_state = g_pause.on_toggle(0, g_host_name, was, notice);
        if (!notice.empty())
            g_board.notify(0, notice);
        g_pause_seen = *df::global::pause_state;
    }
};
// above DFHack's overlay (100): higher priority runs first, i.e. further out in the chain
IMPLEMENT_VMETHOD_INTERPOSE_PRIO(dwarfmode_hook, render, 200);
IMPLEMENT_VMETHOD_INTERPOSE_PRIO(dwarfmode_hook, feed, 200);
IMPLEMENT_VMETHOD_INTERPOSE_PRIO(dwarfmode_hook, logic, 200);

std::vector<hud::Participant> participants() {
    std::vector<hud::Participant> v{{0, g_host_name, 0}};
    for (auto &c : conns())
        if (!c->ui.empty())
            v.push_back({c->id, c->name, c->id});
    return v;
}

} // namespace

bool start(const config::Config &cfg, DFHack::Plugin *plugin, std::string &err) {
    g_plugin = plugin;
    const std::string &bind_address = cfg.bind;
    const int port = cfg.port;
    if (g_running) {
        err = "already hosting on " + g_bind + ":" + std::to_string(g_port);
        return false;
    }
    auto svr = std::make_unique<httplib::Server>();
    svr->WebSocket(proto::kPath, handle);
    svr->Get("/", [](const httplib::Request &, httplib::Response &res) {
        res.set_content("dfplex host. Connect from Dwarf Fortress with: dfplex join HOST\n", "text/plain");
    });
    if (!svr->bind_to_port(bind_address, port)) {
        err = "could not listen on " + bind_address + ":" + std::to_string(port) + " (port in use?)";
        return false;
    }
    pausepolicy::Policy policy;
    if (!pausepolicy::parse(cfg.pause, policy)) {
        err = "\"pause\" in " + std::string(config::path()) + " must be \"anyone\", \"host\" or \"consensus\"";
        return false;
    }
    if (!INTERPOSE_HOOK(dwarfmode_hook, render).apply(true) || !INTERPOSE_HOOK(dwarfmode_hook, feed).apply(true) ||
        !INTERPOSE_HOOK(dwarfmode_hook, logic).apply(true)) {
        INTERPOSE_HOOK(dwarfmode_hook, render).apply(false);
        INTERPOSE_HOOK(dwarfmode_hook, feed).apply(false);
        INTERPOSE_HOOK(dwarfmode_hook, logic).apply(false);
        err = "could not hook the fortress screen";
        return false;
    }
    // without it, players with their own window size simply get their input applied later
    // (never: see main_thread_done_with_gps), so it is required too
    if (!INTERPOSE_HOOK(renderer_display_hook, tidy_tile_cache).apply(true) ||
        !INTERPOSE_HOOK(renderer_display_hook, render).apply(true)) {
        INTERPOSE_HOOK(renderer_display_hook, tidy_tile_cache).apply(false);
        INTERPOSE_HOOK(renderer_display_hook, render).apply(false);
        INTERPOSE_HOOK(dwarfmode_hook, render).apply(false);
        INTERPOSE_HOOK(dwarfmode_hook, feed).apply(false);
        INTERPOSE_HOOK(dwarfmode_hook, logic).apply(false);
        err = "could not hook DF's renderer";
        return false;
    }
    g_server = std::move(svr);
    g_bind = bind_address;
    g_port = port;
    g_password = cfg.password;
    g_host_name = clean_name(cfg.host_name);
    if (g_host_name.empty())
        g_host_name = "host";
    g_max_players = cfg.max_players > 0 ? cfg.max_players : 8;
    g_rejoin = std::chrono::minutes(std::max(0, cfg.rejoin_minutes));
    g_pause.set_policy(policy);
    g_pause_seen = df::global::pause_state && *df::global::pause_state;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_bans = cfg.bans;
    }
    prepare_overlay_relayout();
    g_running = true;
    // rebuild DF's minimap: earlier dfplex builds painted other players' boxes into it
    if (auto *game = df::global::game) {
        game->minimap.mustmake = 1;
        game->minimap.update = 1;
    }
    g_server_thread = std::thread([] { g_server->listen_after_bind(); });
    return true;
}

// Command context (core held): may run DF's destructors.
void stop() {
    if (!g_running)
        return;
    g_running = false;
    INTERPOSE_HOOK(dwarfmode_hook, render).apply(false);
    INTERPOSE_HOOK(dwarfmode_hook, feed).apply(false);
    INTERPOSE_HOOK(dwarfmode_hook, logic).apply(false);
    INTERPOSE_HOOK(renderer_display_hook, tidy_tile_cache).apply(false);
    INTERPOSE_HOOK(renderer_display_hook, render).apply(false);
    // DF's main thread may be inside a renderer hook right now; let it leave our code (it
    // may also still hold g_display_mu between them -- nobody waits for it after this)
    for (int i = 0; i < 200 && g_in_renderer_hooks.load() > 0; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    for (auto &c : conns()) {
        std::lock_guard<std::mutex> lk(c->mu);
        c->closed = true;
        c->cv.notify_all();
    }
    g_server->stop();
    if (g_server_thread.joinable())
        g_server_thread.join();
    g_server.reset();
    for (auto &c : conns())
        drop_ui(*c);
    drop_parked();
    std::lock_guard<std::mutex> lk(g_mu);
    g_conns.clear();
}

bool running() { return g_running; }


void request_viewport_dump(int mouse_x, int mouse_y) {
    g_dump_mouse_x = mouse_x;
    g_dump_mouse_y = mouse_y;
    g_dump_viewport = 100;
    g_dumped_viewports.clear();
}

void fake_cursor(const std::string &name, int x, int y, int z) {
    presence::Cursor c;
    c.id = 1000 + int(g_fake_cursors.size());
    c.name = name;
    c.color = int(g_fake_cursors.size()) + 3;
    c.x = x; c.y = y; c.z = z;
    c.valid = true;
    g_fake_cursors.push_back(c);
}

void on_world_unloaded() {
    for (auto &c : conns()) {
        drop_ui(*c);
        c->ui_error.clear();
    }
    drop_parked(); // their menus refer to the world that just went away
}

namespace {

// "#3", or a player name (any case)
std::shared_ptr<Conn> find_player(const std::string &target) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto &c : g_conns) {
        std::lock_guard<std::mutex> lk2(c->mu);
        if (c->closed || c->close_after_send)
            continue;
        if ((target.size() > 1 && target[0] == '#' && target.substr(1) == std::to_string(c->id)) ||
            c->key == lower(target))
            return c;
    }
    return nullptr;
}

bool persist_bans(std::string &err) {
    std::vector<std::string> copy;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        copy = g_bans;
    }
    return config::save_bans(copy, err);
}

} // namespace

bool pin_mouse(const std::string &target, int x, int y, std::string &err) {
    auto c = g_running ? find_player(target) : nullptr;
    if (!c) {
        err = "no such player: " + target;
        return false;
    }
    c->pin_x = x, c->pin_y = y;
    if (x >= 0) {
        c->mouse.x = x, c->mouse.y = y, c->mouse.tracking = 1;
        c->mouse.px = x * gps->tile_pixel_x + gps->tile_pixel_x / 2;
        c->mouse.py = y * gps->tile_pixel_y + gps->tile_pixel_y / 2;
    }
    return true;
}

bool kick(const std::string &target, const std::string &reason, std::string &done, std::string &err) {
    if (!g_running) {
        err = "not hosting";
        return false;
    }
    auto c = find_player(target);
    if (!c) {
        err = "no player '" + target + "' is connected (see dfplex status)";
        return false;
    }
    std::string why = reason.empty() ? "kicked by the host" : "kicked by the host: " + reason;
    kick(*c, why, false); // their open menus are forgotten: kicking also fixes a stuck player
    log_event(who(*c) + " kicked" + (reason.empty() ? "" : ": " + reason));
    done = "kicked '" + c->name + "'";
    return true;
}

bool ban(const std::string &target, std::string &done, std::string &err) {
    auto c = g_running ? find_player(target) : nullptr;
    std::string entry;
    if (c)
        entry = c->ip; // a connected player: their address
    else if (target.rfind("name:", 0) == 0)
        entry = "name:" + lower(target.substr(5));
    else if (target.find_first_not_of("0123456789.:abcdefABCDEF") == std::string::npos && target.find_first_of(".:") != std::string::npos)
        entry = target; // an IP address
    else
        entry = "name:" + lower(target);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (std::find(g_bans.begin(), g_bans.end(), entry) == g_bans.end())
            g_bans.push_back(entry);
    }
    if (!persist_bans(err))
        return false;
    done = "banned " + entry;
    if (c) {
        kick(*c, "banned by the host", false);
        log_event(who(*c) + " banned (" + entry + ")");
        done += " ('" + c->name + "', disconnected)";
    } else {
        log_event("banned " + entry);
    }
    return true;
}

bool unban(const std::string &target, std::string &done, std::string &err) {
    size_t n = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto before = g_bans.size();
        g_bans.erase(std::remove_if(g_bans.begin(), g_bans.end(),
                                    [&](const std::string &b) {
                                        return b == target || b == "name:" + lower(target) || b == lower(target);
                                    }),
                     g_bans.end());
        n = before - g_bans.size();
    }
    if (!n) {
        err = "'" + target + "' is not banned (see dfplex bans)";
        return false;
    }
    if (!persist_bans(err))
        return false;
    log_event("unbanned " + target);
    done = "unbanned " + target;
    return true;
}

std::vector<std::string> bans() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_bans;
}

bool set_pause_policy(const std::string &policy, std::string &err) {
    pausepolicy::Policy p;
    if (!pausepolicy::parse(policy, p)) {
        err = "pause policy must be anyone, host or consensus";
        return false;
    }
    g_pause.set_policy(p);
    g_board.announce(std::string("Pause policy: ") + pausepolicy::name(p) +
                     (p == pausepolicy::Policy::Host        ? " (only the host pauses and resumes)"
                      : p == pausepolicy::Policy::Consensus ? " (resumes once everyone who paused resumes)"
                                                            : " (anyone pauses and resumes)"));
    log_event(std::string("pause policy: ") + pausepolicy::name(p));
    return true;
}

std::string pause_policy() { return pausepolicy::name(g_pause.policy()); }

bool say(const std::string &text, std::string &err) {
    if (!g_running) {
        err = "not hosting";
        return false;
    }
    handle_chat({0, g_host_name, 0}, text);
    return true;
}

bool open_chat(DFHack::Plugin *plugin, std::string &err) {
    if (!g_running) {
        err = "not hosting";
        return false;
    }
    if (g_host_typing)
        return true;
    if (!chatscreen::show(
            plugin, [](const std::string &line) { handle_chat({0, g_host_name, 0}, line); },
            [] { g_host_typing = false; }, err))
        return false;
    g_host_typing = true;
    return true;
}

void print_status(DFHack::color_ostream &out) {

    if (!g_running) {
        out.print("host: not running\n");
        return;
    }
    auto cs = conns();
    out.print("host: listening on {}:{} as '{}' ({} player{}, max {}, {})\n", g_bind, g_port, g_host_name, cs.size(),
              cs.size() == 1 ? "" : "s", g_max_players, g_password.empty() ? "NO password" : "password set");
    for (auto &c : cs) {
        out.print("  #{} {} from {}: {} frames, {} KB sent, {} textures sent ({} resent after changing); "
                  "{} captured, {} identical, {} inputs received\n", c->id,
                  c->name, c->addr, c->frames_sent.load(), c->bytes_sent.load() / 1024, c->sent_tex.size(),
                  c->tex_changed.load(), c->captured.load(), c->identical.load(), c->inputs_rx.load());
        out.print("      view: {}{}\n",
                  c->ui.empty() ? "watching the host's screen"
                                : "own UI state, " + std::to_string(c->passes.load()) + " render passes, focus " +
                                      c->focus + ", camera " + std::to_string(c->ui.view.window_x) + "," +
                                      std::to_string(c->ui.view.window_y) + "," + std::to_string(c->ui.view.window_z) +
                                      (uistate::placing(c->ui).empty() ? "" : ", placing " + uistate::placing(c->ui)) +
                                      (c->last_repair.empty() ? "" : ", last repair: " + c->last_repair),
                  c->ui_error.empty() ? "" : " (" + c->ui_error + ")");
        if (!c->screens.empty())
            out.print("      screen: {}, zoom {}, force_full {}\n", c->screens.layout().str(), c->screens.zoom(),
                      c->screens.force_full());
    }
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto &p : g_parked)
        out.print("  '{}' left {} s ago; their place is kept for {} min\n", p.name,
                  std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - p.since).count(), g_rejoin.count());
}

void info(Json::Value &v) {
    v["hosting"] = g_running.load();
    if (!g_running)
        return;
    v["bind"] = g_bind;
    v["port"] = g_port;
    v["password_set"] = !g_password.empty();
    v["max_players"] = g_max_players;
    v["name"] = g_host_name;
    v["pause"] = pausepolicy::name(g_pause.policy());
    Json::Value players(Json::arrayValue);
    for (auto &c : conns()) {
        {
            std::lock_guard<std::mutex> lk(c->mu);
            if (c->closed || c->close_after_send)
                continue;
        }
        Json::Value p;
        p["id"] = c->id;
        p["name"] = c->name;
        p["address"] = c->ip;
        p["view"] = c->ui.empty() ? std::string("watching the host") : c->focus;
        players.append(p);
    }
    v["players"] = players;
    Json::Value kept(Json::arrayValue);
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto &p : g_parked)
        kept.append(p.name);
    v["kept"] = kept;
}

void update() {
    if (!g_running)
        return;

    // lifecycle (UI states are only ever created, moved and destroyed here, on this thread)
    auto now = Clock::now();
    {
        // closed connections: park the player's UI state for a rejoin, or destroy it
        std::vector<std::shared_ptr<Conn>> closed;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto &c : g_conns) {
                std::lock_guard<std::mutex> lk2(c->mu);
                if (c->closed && !c->ws)
                    closed.push_back(c);
            }
        }
        for (auto &c : closed) {
            bool keep;
            {
                std::lock_guard<std::mutex> lk(c->mu);
                keep = c->keep_state;
            }
            c->screens.destroy();
            hover::release(c->look);
            std::vector<Parked> replaced;
            if (keep && !c->ui.empty() && g_rejoin.count() > 0) {
                Parked p;
                p.id = c->id;
                p.key = c->key;
                p.name = c->name;
                p.ui = std::move(c->ui);
                p.refs = std::move(c->refs);
                p.zoom = c->zoom;
                p.since = now;
                std::lock_guard<std::mutex> lk(g_mu);
                for (auto it = g_parked.begin(); it != g_parked.end();)
                    if (it->key == p.key) {
                        replaced.push_back(std::move(*it));
                        it = g_parked.erase(it);
                    } else {
                        ++it;
                    }
                g_parked.push_back(std::move(p));
            } else {
                drop_ui(*c);
            }
            for (auto &r : replaced)
                drop_ui(r.ui);
            bool replaced_by_same_player = false; // their new connection took over
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_conns.erase(std::remove(g_conns.begin(), g_conns.end(), c), g_conns.end());
                for (auto &o : g_conns)
                    replaced_by_same_player |= o->id == c->id;
            }
            if (!replaced_by_same_player) {
                g_pause.forget(c->id);
                g_board.announce(c->name + " left");
            }
        }
        // places kept too long
        std::vector<Parked> expired;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto it = g_parked.begin(); it != g_parked.end();)
                if (now - it->since > g_rejoin) {
                    expired.push_back(std::move(*it));
                    it = g_parked.erase(it);
                } else {
                    ++it;
                }
        }
        for (auto &p : expired) {
            log_event("'" + p.name + "' did not come back within " + std::to_string(g_rejoin.count()) +
                      " min; their open menus and camera are forgotten");
            drop_ui(p.ui);
        }
    }
    // the pause flag changed outside any input dfplex fed or saw (DF paused itself, a click the
    // host's feed hook does not see, another tool): consensus may have to keep it paused
    if (df::global::pause_state && *df::global::pause_state != g_pause_seen) {
        std::string notice;
        *df::global::pause_state = g_pause.on_external(*df::global::pause_state, notice);
        if (!notice.empty())
            g_board.notify(0, notice);
        g_pause_seen = *df::global::pause_state;
    }
    if (DFHack::World::isFortressMode() && DFHack::Core::getInstance().isMapLoaded())
        steer_camera(g_host_steer, 0); // the host's own /follow, /goto (its state is live here)
    auto cs = conns();
    share_popups(cs);
    if (cs.empty())
        return;
    // players without a UI state: their own from before (rejoin), or a new one once a fortress is up
    for (auto &c : cs) {
        if (!c->ui.empty())
            continue;
        if (auto prev = c->predecessor.lock(); prev && !prev->ui.empty())
            continue; // their previous connection still has it; parked once it has closed
        std::optional<Parked> back;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto it = std::find_if(g_parked.begin(), g_parked.end(), [&](const Parked &p) { return p.key == c->key; });
            if (it != g_parked.end()) {
                back = std::move(*it);
                g_parked.erase(it);
            }
        }
        if (back) {
            c->ui = std::move(back->ui);
            c->refs = std::move(back->refs);
            c->zoom = back->zoom;
            c->ui_error.clear();
            auto secs = std::chrono::duration_cast<std::chrono::seconds>(now - back->since).count();
            log_event(who(*c) + " is back where they left off " + std::to_string(secs) + " s ago");
            if (!c->predecessor.lock())
                g_board.announce(c->name + " is back");
            continue;
        }
        std::string err;
        if (uistate::can_operate(err) && uistate::create(c->ui, err)) {
            c->ui_error.clear();
            log_event(who(*c) + " has their own UI state");
            g_board.announce(c->name + " joined");
        } else {
            if (err != c->ui_error)
                log_event(who(*c) + " is watching the host's view: " + err);
            c->ui_error = err;
        }
    }
    for (auto &c : cs) {
        std::deque<std::pair<uint8_t, std::string>> chat;
        {
            std::lock_guard<std::mutex> lk(c->mu);
            chat.swap(c->chat_in);
        }
        for (auto &[kind, text] : chat) {
            if (kind == proto::CHAT_OPENED || kind == proto::CHAT_CLOSED) {
                c->typing = kind == proto::CHAT_OPENED;
                c->dirty = true;
            } else if (kind == proto::CHAT_LINE) {
                handle_chat({c->id, c->name, c->id}, text);
            }
        }
    }
    for (auto &c : cs)
        maintain_screens(*c);
    apply_player_inputs();

    for (auto &c : cs) {
        if (!c->consts_sent) {
            auto v = gpsconst::read();
            proto::Writer w(proto::S_GPSCONST);
            w.put(uint32_t(v.size()));
            for (auto x : v)
                w.put(x);
            push_msg(*c, std::move(w.data()));
            c->consts_sent = true;
        }
        recheck_textures(*c);
        serve_textures(*c);
    }

    {
        std::string away = host_away_reason();
        for (auto &c : cs)
            send_banner(*c, away);
    }

    // Players without their own UI state yet (no fortress loaded) watch the host's screen --
    // unless their client draws at its own size (F_LAYOUT): it would skip host-sized frames,
    // so it keeps its last frame under the banner instead.
    static Clock::time_point last_capture;
    if (now - last_capture < kFrameInterval)
        return;
    std::shared_ptr<std::vector<uint8_t>> f;
    for (auto &c : cs) {
        if (!c->ui.empty())
            continue;
        {
            std::lock_guard<std::mutex> lk(c->mu);
            if (c->wanted_layout) {
                c->inputs.clear();
                continue;
            }
        }
        if (!f) {
            f = std::make_shared<std::vector<uint8_t>>();
            frame::capture(*f);
            last_capture = now;
        }
        {
            std::lock_guard<std::mutex> lk(c->mu);
            c->frame = f;
            c->inputs.clear(); // nothing to drive yet
        }
        c->cv.notify_one();
    }
}

} // namespace dfplex::host
