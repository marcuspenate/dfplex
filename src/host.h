#pragma once
// Host side: WebSocket server that streams frames to dfplex clients and applies their input.
//
// Threads: httplib's pool runs one reader per connection plus a writer thread per connection
// that delta-encodes, compresses and sends. The simulation thread (update(), from
// plugin_onupdate) only copies the latest frame, reads requested textures, and applies input.

#include <string>

namespace DFHack { class color_ostream; }

namespace dfplex::host {

bool start(const std::string &bind_address, int port, const std::string &password, int max_players,
           std::string &err);
void stop();
bool running();
void print_status(DFHack::color_ostream &out);

// Simulation thread (plugin_onupdate, core held).
void update();
// The world went away: drop every player's UI state (recreated when a fortress loads).
void on_world_unloaded();
// Dev: draw a fake participant's cursor at a map tile in every view.
void fake_cursor(const std::string &name, int x, int y, int z);

} // namespace dfplex::host
