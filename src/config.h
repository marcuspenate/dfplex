#pragma once
// Host settings: dfhack-config/dfplex.json (created with defaults on first use).
//   { "port": 8765, "bind": "0.0.0.0", "password": "", "max_players": 8 }
// An empty password lets anyone who can reach the port join -- set one before hosting on a
// network you do not control.

#include <string>

namespace dfplex::config {

struct Config {
    int port = 8765;
    std::string bind = "0.0.0.0";
    std::string password;
    int max_players = 8;
};

// Reads the config file (writing the defaults if it does not exist). `note` describes problems.
Config load(std::string &note);
const char *path();

} // namespace dfplex::config
