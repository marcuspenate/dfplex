#pragma once
// Host side: WebSocket server that streams frames to dfplex clients and applies their input.
//
// Threads: httplib's pool runs one reader per connection plus a writer thread per connection
// that delta-encodes, compresses and sends. The simulation thread (update(), from
// plugin_onupdate) only copies the latest frame, reads requested textures, and applies input.

#include <string>
#include <vector>

#include "config.h"

namespace DFHack { class color_ostream; class Plugin; }
namespace Json { class Value; }

namespace dfplex::host {

// `plugin` owns the screens the host shows (its chat box).
bool start(const config::Config &cfg, DFHack::Plugin *plugin, std::string &err);
void stop();
bool running();
void print_status(DFHack::color_ostream &out);
// For the in-game window (gui/dfplex): hosting settings, players, places kept.
void info(Json::Value &out);

// Simulation thread (plugin_onupdate, core held).
void update();
// The world went away: drop every player's UI state (recreated when a fortress loads).
void on_world_unloaded();
// Player management (command context, core held). `target` is a player name or "#ID";
// `done` describes what happened.
// kick: disconnect them (they may join again; their open menus are forgotten).
bool kick(const std::string &target, const std::string &reason, std::string &done, std::string &err);
// Developer: holds a player's hover position at interface tile (x, y) whatever their client
// reports (x < 0: off again), for testing what others see of their cursor and drags.
bool pin_mouse(const std::string &target, int x, int y, std::string &err);
// ban: a connected player's IP address, or an IP, or a name ("name:NAME" or a bare name);
// saved in the config file. Banning a connected player also disconnects them.
bool ban(const std::string &target, std::string &done, std::string &err);
bool unban(const std::string &target, std::string &done, std::string &err);
std::vector<std::string> bans();
// Changes who may pause (anyone/host/consensus) until hosting stops; the config file sets
// the starting policy.
bool set_pause_policy(const std::string &policy, std::string &err);
std::string pause_policy();

// Chat as the host (command context, core held): a line (or /command), or the chat box.
bool say(const std::string &text, std::string &err);
bool open_chat(DFHack::Plugin *plugin, std::string &err);

// Dev: draw a fake participant's cursor at a map tile in every view.
void fake_cursor(const std::string &name, int x, int y, int z);
// Developer: logs some map layers DF drew (main viewport designation/interface...) in each
// participant's next frame, before dfplex's own marks; players' mouse at (x, y) if given.
void request_viewport_dump(int mouse_x = -1, int mouse_y = -1);

} // namespace dfplex::host
