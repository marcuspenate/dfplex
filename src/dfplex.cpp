// DFPlex for Dwarf Fortress 53.x -- simultaneous multiplayer fortress mode.
// Port of DFPlex (c) white-rabbit, Zlib license. See LICENSE.

#include "Core.h"
#include "Debug.h"
#include "PluginManager.h"

#include "modules/Gui.h"
#include "modules/Hotkey.h"

#include "df/gamest.h"
#include "df/graphic.h"
#include "df/interface_key.h"
#include "df/zoom_commands.h"
#include "df/enabler.h"
#include "df/renderer.h"
#include "df/init_display_flags.h"
#include "df/init_display.h"
#include "df/init.h"
#include "df/main_interface.h"

#include "json/json.h"

#include "client.h"
#include "config.h"
#include "devtools.h"
#include "host.h"
#include "protocol.h"
#include "typescan.h"
#include "uistate.h"
#include "viewer.h"
#include "window.h"

#include <map>
#include <string>
#include <vector>

using namespace DFHack;

DFHACK_PLUGIN("dfplex");
DFHACK_PLUGIN_IS_ENABLED(is_enabled);

REQUIRE_GLOBAL(game);
REQUIRE_GLOBAL(gps);
REQUIRE_GLOBAL(gview);
REQUIRE_GLOBAL(plotinfo);
REQUIRE_GLOBAL(window_x);
REQUIRE_GLOBAL(window_y);
REQUIRE_GLOBAL(window_z);
REQUIRE_GLOBAL(cursor);
REQUIRE_GLOBAL(selection_rect);
REQUIRE_GLOBAL(pause_state);

namespace DFHack {
DBG_DECLARE(dfplex, core, DebugCategory::LINFO);
}

// ---------------------------------------------------------------------------------------
// Hotseat: a local test of per-player UI state. Several named UI states share the one DF
// window; `switch` makes another one live. Proves state creation/exchange/destruction
// before any networking exists.

namespace {

std::string g_resident = "host";
std::map<std::string, dfplex::uistate::State> g_stashed; // every non-resident player

void destroy_all_stashed(color_ostream &out) {
    for (auto &[name, st] : g_stashed) {
        std::string err;
        if (!dfplex::uistate::destroy(st, err))
            out.printerr("dfplex: could not destroy state '{}' ({}); leaking it\n", name, err);
    }
    g_stashed.clear();
}

command_result hotseat(color_ostream &out, const std::vector<std::string> &p) {
    std::string err;
    const std::string sub = p.size() > 1 ? p[1] : "list";
    const std::string name = p.size() > 2 ? p[2] : "";

    if (sub == "list") {
        out.print("live: {}\n", g_resident);
        for (auto &[n, st] : g_stashed)
            out.print("stashed: {} (camera {},{},{})\n", n, st.view.window_x, st.view.window_y,
                      st.view.window_z);
        return CR_OK;
    }
    if (sub == "inspect") {
        out.print("{} (live):\n", g_resident);
        dfplex::uistate::print_live(out);
        for (auto &[n, st] : g_stashed) {
            out.print("{} (stashed):\n", n);
            dfplex::uistate::print_stashed(out, st);
        }
        return CR_OK;
    }
    if (sub == "next") {
        if (g_stashed.empty()) {
            out.printerr("dfplex: no other UI states (create one with: dfplex hotseat new NAME)\n");
            return CR_FAILURE;
        }
        // cycle in name order: first stashed name after the resident's, wrapping around
        auto it = g_stashed.upper_bound(g_resident);
        std::string target = (it == g_stashed.end() ? g_stashed.begin() : it)->first;
        return hotseat(out, {"hotseat", "switch", target});
    }
    if (name.empty())
        return CR_WRONG_USAGE;

    if (sub == "new") {
        if (name == g_resident || g_stashed.count(name)) {
            out.printerr("dfplex: '{}' already exists\n", name);
            return CR_FAILURE;
        }
        dfplex::uistate::State st;
        if (!dfplex::uistate::create(st, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        g_stashed.emplace(name, std::move(st));
        out.print("created UI state '{}'\n", name);
        return CR_OK;
    }
    if (sub == "switch") {
        if (name == g_resident)
            return CR_OK;
        auto it = g_stashed.find(name);
        if (it == g_stashed.end()) {
            out.printerr("dfplex: no such state '{}'\n", name);
            return CR_FAILURE;
        }
        if (!dfplex::uistate::can_operate(err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        dfplex::uistate::State st = std::move(it->second);
        g_stashed.erase(it);
        dfplex::uistate::exchange(st); // st now holds the previous resident's state
        g_stashed.emplace(g_resident, std::move(st));
        g_resident = name;
        out.print("now live: {}\n", g_resident);
        return CR_OK;
    }
    if (sub == "delete") {
        auto it = g_stashed.find(name);
        if (it == g_stashed.end()) {
            out.printerr("dfplex: '{}' is not a stashed state (switch away from it first)\n", name);
            return CR_FAILURE;
        }
        if (!dfplex::uistate::destroy(it->second, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        g_stashed.erase(it);
        out.print("deleted UI state '{}'\n", name);
        return CR_OK;
    }
    return CR_WRONG_USAGE;
}

// Ctrl-Shift-M opens the in-game window anywhere (title screen, fortress, while joined).
// Not from plugin_init: at DF startup DFHack loads plugins before it creates its hotkey
// manager, and getHotkeyManager() then returns an uninitialised pointer (null on Linux by
// luck, garbage on Windows: a crash at startup). State-change events and commands only ever
// arrive once DFHack is fully up.
void ensure_hotkey() {
    static bool bound = false;
    if (bound)
        return;
    if (auto *hk = Core::getInstance().getHotkeyManager()) {
        hk->removeKeybind("Ctrl-Shift-M", true, "gui/dfplex");
        hk->addKeybind("Ctrl-Shift-M", "gui/dfplex");
        bound = true;
    }
}

command_result do_command(color_ostream &out, std::vector<std::string> &params) {
    ensure_hotkey();
    if (params.empty() || params[0] == "status") {
        out.print("dfplex: {}\n", is_enabled ? "enabled" : "disabled");
        out.print("  gps dim: {} x {} tiles\n", gps->dimx, gps->dimy);
        out.print("  sizeof(main_interface) = {} bytes\n", sizeof(df::main_interface));
        auto vs = Gui::getCurViewscreen(true);
        out.print("  focus: {}\n", vs ? Gui::getFocusStrings(vs).front() : std::string("<none>"));
        out.print("  live UI state: {} ({} stashed)\n", g_resident, g_stashed.size());
        dfplex::host::print_status(out);
        dfplex::client::print_status(out);
        return CR_OK;
    }
    if (params[0] == "hotseat")
        return hotseat(out, params);
    if (params[0] == "host") {
        std::string err;
        if (params.size() > 1 && params[1] == "stop") {
            dfplex::host::stop();
            is_enabled = false;
            out.print("dfplex: stopped hosting\n");
            return CR_OK;
        }
        std::string note;
        auto cfg = dfplex::config::load(note);
        if (!note.empty())
            out.printerr("dfplex: {}\n", note);
        if (params.size() > 1)
            cfg.port = atoi(params[1].c_str());
        if (params.size() > 2)
            cfg.bind = params[2];
        int port = cfg.port;
        std::string bind = cfg.bind;
        if (port <= 0 || port > 65535 || !dfplex::host::start(cfg, plugin_self, err)) {
            out.printerr("dfplex: {}\n", err.empty() ? "invalid port" : err);
            return CR_FAILURE;
        }
        is_enabled = true; // DFHack only calls plugin_onupdate for enabled plugins
        out.print("dfplex: hosting on {}:{} -- players connect with: dfplex join <this-ip>{} NAME{}\n", bind, port,
                  port == dfplex::proto::kDefaultPort ? "" : ":" + std::to_string(port),
                  cfg.password.empty() ? "" : " PASSWORD");
        if (cfg.password.empty())
            out.printerr("dfplex: no password set -- anyone who can reach this port can join. Set one in {}\n",
                         dfplex::config::path());
        return CR_OK;
    }
    if (params[0] == "join") {
        // no arguments: the last game joined successfully (dfhack-config/dfplex.json "join")
        std::string note;
        auto last = dfplex::config::load(note).join;
        std::string addr = params.size() > 1 ? params[1] : last.address.empty() ? "localhost" : last.address;
        std::string hostname = addr;
        int port = dfplex::proto::kDefaultPort;
        if (auto colon = addr.rfind(':'); colon != std::string::npos) {
            hostname = addr.substr(0, colon);
            port = atoi(addr.c_str() + colon + 1);
        }
        std::string name = params.size() > 2 ? params[2] : last.name.empty() ? "player" : last.name;
        std::string password = params.size() > 3 ? params[3] : params.size() > 1 ? "" : last.password;
        std::string err;
        if (!dfplex::client::join(hostname, port, name, password, plugin_self, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        out.print("dfplex: joining {}:{} as '{}' (Ctrl-Shift-L or 'dfplex leave' to disconnect)\n", hostname, port, name);
        Core::getInstance().runCommand(out, "keybinding add Ctrl-Shift-L@dfhack/dfplex/viewer \"dfplex leave\"");
        return CR_OK;
    }
    if (params[0] == "leave") {
        dfplex::client::leave();
        return CR_OK;
    }
    if ((params[0] == "kick" || params[0] == "ban" || params[0] == "unban") && params.size() >= 2) {
        std::string done, err, reason;
        for (size_t i = 2; i < params.size(); ++i)
            reason += (reason.empty() ? "" : " ") + params[i];
        bool ok = params[0] == "kick"  ? dfplex::host::kick(params[1], reason, done, err)
                  : params[0] == "ban" ? dfplex::host::ban(params[1], done, err)
                                       : dfplex::host::unban(params[1], done, err);
        if (!ok) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        out.print("dfplex: {}\n", done);
        return CR_OK;
    }
    if (params[0] == "pause") {
        std::string err;
        if (params.size() >= 2 && !dfplex::host::set_pause_policy(params[1], err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        out.print("dfplex: pause policy {}\n", dfplex::host::pause_policy());
        return CR_OK;
    }
    if (params[0] == "chat") { // Ctrl-T: the chat box; with text: say it
        std::string text, err;
        for (size_t i = 1; i < params.size(); ++i)
            text += (text.empty() ? "" : " ") + params[i];
        bool ok = dfplex::viewer::is_showing()
                      ? (text.empty() ? dfplex::viewer::open_chat(err) : dfplex::viewer::say(text, err))
                      : (text.empty() ? dfplex::host::open_chat(plugin_self, err) : dfplex::host::say(text, err));
        if (!ok) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "info") { // JSON for gui/dfplex
        Json::Value v, h, c;
        dfplex::host::info(h);
        dfplex::client::info(c);
        v["host"] = h;
        v["client"] = c;
        v["map_loaded"] = Core::getInstance().isMapLoaded();
        std::string note;
        auto last = dfplex::config::load(note).join; // the last game joined successfully
        v["last_join"]["address"] = last.address;
        v["last_join"]["name"] = last.name;
        v["last_join"]["password"] = last.password;
        Json::StreamWriterBuilder b;
        b["indentation"] = "";
        out.print("{}\n", Json::writeString(b, v));
        return CR_OK;
    }
    if (params[0] == "bans") {
        auto list = dfplex::host::bans();
        if (list.empty())
            out.print("dfplex: nobody is banned\n");
        for (auto &b : list)
            out.print("  {}\n", b);
        return CR_OK;
    }
    if (params[0] == "scan" && params.size() == 3) {
        std::string summary;
        bool ok = dfplex::scan_type_to_file(params[1], params[2], summary);
        out.print("{}\n", summary);
        return ok ? CR_OK : CR_FAILURE;
    }
    if (params[0] == "frame-save" && params.size() == 2) {
        std::string err;
        if (!dfplex::devtools::frame_save(out, params[1], err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "frame-show" && params.size() == 2) {
        std::string err;
        if (!dfplex::devtools::frame_show(out, params[1], plugin_self, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "ui-scale" && params.size() == 2) { // dev: change this DF's interface scale
        int pct = std::atoi(params[1].c_str());
        if (pct < 50 || pct > 400) {
            out.printerr("ui-scale: percentage 50..400\n");
            return CR_FAILURE;
        }
        auto &d = df::global::init->display;
        d.flag.set(df::init_display_flags::INTERFACE_SCALING_TO_DESIRED_HEIGHT_WIDTH, false);
        d.interface_scaling_percentage = pct;
        // what DF's settings screen does: recompute the grid on the main thread
        dfplex::window::run_on_render_thread([] {
            if (df::global::enabler && df::global::enabler->renderer)
                df::global::enabler->renderer->zoom(df::zoom_commands::zoom_resetgrid);
        });
        out.print("interface scale {}%\n", pct);
        return CR_OK;
    }
    if (params[0] == "fake-cursor" && params.size() == 5) {
        dfplex::host::fake_cursor(params[1], atoi(params[2].c_str()), atoi(params[3].c_str()), atoi(params[4].c_str()));
        return CR_OK;
    }
    if (params[0] == "pin-mouse" && (params.size() == 2 || params.size() == 4)) { // dev
        std::string err;
        int x = params.size() == 4 ? atoi(params[2].c_str()) : -1, y = params.size() == 4 ? atoi(params[3].c_str()) : -1;
        if (!dfplex::host::pin_mouse(params[1], x, y, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "viewport-dump") { // dev: log the map-overlay tiles of everyone's next frame
        if (params.size() == 3)
            dfplex::host::request_viewport_dump(atoi(params[1].c_str()), atoi(params[2].c_str()));
        else
            dfplex::host::request_viewport_dump();
        return CR_OK;
    }
    if (params[0] == "window" && params.size() == 3) {
        if (!dfplex::window::request_size(atoi(params[1].c_str()), atoi(params[2].c_str()))) {
            out.printerr("dfplex: cannot resize the window\n");
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "sdl-key" && params.size() == 2) {
        std::string err;
        if (!dfplex::devtools::sdl_key(out, params[1], err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    if (params[0] == "probe-fresh") {
        std::string err;
        if (!dfplex::uistate::probe_fresh(out, params.size() > 1 ? params[1] : std::string(), err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        return CR_OK;
    }
    return CR_WRONG_USAGE;
}

} // namespace

DFhackCExport command_result plugin_init(color_ostream &out, std::vector<PluginCommand> &commands) {
    commands.push_back(PluginCommand(
        // guard: hotkeys anywhere -- DFHack's default allows plugin hotkeys only with a fort or
        // adventure loaded, which a client joined from the title screen never has, so the
        // Ctrl-Shift-L leave binding silently did nothing.
        "dfplex", "Simultaneous multiplayer fortress mode.", do_command, DFHack::Gui::anywhere_hotkey,
        "dfplex [status]   (Ctrl-Shift-M or gui/dfplex: the multiplayer window)\n"
        "dfplex host [PORT [BIND]] | dfplex host stop\n"
        "    Let other players join this fortress. Settings (port, password, max players) are in\n"
        "    dfhack-config/dfplex.json.\n"
        "dfplex kick PLAYER [REASON]   disconnect a player (PLAYER: name or #id, see status)\n"
        "dfplex ban PLAYER|IP|name:NAME | dfplex unban ENTRY | dfplex bans\n"
        "    Refuse a player from now on (a connected player is banned by IP address).\n"
        "dfplex chat [TEXT]   (Ctrl-T) chat with everyone; /help in chat lists commands\n"
        "dfplex pause [anyone|host|consensus]\n"
        "    Who may pause and resume (consensus: resumes once everyone who paused resumes).\n"
        "dfplex join [HOST[:PORT] [NAME [PASSWORD]]] | dfplex leave\n"
        "    Join a dfplex host; your DF shows and controls the host's fortress. HOST is a name\n"
        "    or an IP address. Without arguments: the last game joined successfully.\n"
        "dfplex hotseat [list|new NAME|switch NAME|next|delete NAME]\n"
        "    Local test of per-player UI states sharing the DF window.\n"
        "dfplex scan TYPE FILE        (dev) list unsafe members of a df:: struct\n"
        "dfplex probe-fresh [FILE]    (dev) construct a main_interface in scratch memory\n"
        "dfplex frame-save FILE       (dev) save the current frame + its textures\n"
        "dfplex viewport-dump [X Y]   (dev) log map layers of everyone's next frame\n"
        "dfplex pin-mouse PLAYER [X Y] (dev) hold a player's hover at X Y (no X Y: off)\n"
        "dfplex frame-show FILE       (dev) show a saved frame in the viewer\n"));
    return CR_OK;
}

// Enabled == hosting (as in the original: `enable dfplex`).
DFhackCExport command_result plugin_enable(color_ostream &out, bool enable) {
    if (enable && !dfplex::host::running()) {
        std::string err, note;
        auto cfg = dfplex::config::load(note);
        if (!note.empty())
            out.printerr("dfplex: {}\n", note);
        if (!dfplex::host::start(cfg, plugin_self, err)) {
            out.printerr("dfplex: {}\n", err);
            return CR_FAILURE;
        }
        out.print("dfplex: hosting on {}:{}{}\n", cfg.bind, cfg.port, cfg.password.empty() ? " (no password)" : "");
    } else if (!enable) {
        dfplex::host::stop();
    }
    is_enabled = dfplex::host::running();
    return CR_OK;
}

DFhackCExport command_result plugin_onstatechange(color_ostream &out, state_change_event event) {
    if (event != SC_BEGIN_UNLOAD)
        ensure_hotkey(); // SC_CORE_INITIALIZED at startup; any later event after a hot load
    if (event == SC_WORLD_UNLOADED) {
        dfplex::host::on_world_unloaded();
        // Stashed states may reference objects of the world that just went away. DF's
        // destructor only frees what the interface owns, so run it now and forget them.
        destroy_all_stashed(out);
        g_resident = "host";
    }
    return CR_OK;
}

DFhackCExport command_result plugin_onupdate(color_ostream &out) {
    dfplex::host::update();
    return CR_OK;
}

DFhackCExport command_result plugin_shutdown(color_ostream &out) {
    dfplex::host::stop();
    dfplex::client::leave();
    destroy_all_stashed(out);
    dfplex::window::drain_render_thread(); // no queued main-thread callback may outlive us
    return CR_OK;
}
