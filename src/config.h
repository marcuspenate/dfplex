#pragma once
// Host settings: dfhack-config/dfplex.json (created with defaults on first use).
//   { "port": 8765, "bind": "0.0.0.0", "password": "", "max_players": 8,
//     "rejoin_minutes": 10, "pause": "anyone", "bans": [] }
// An empty password lets anyone who can reach the port join -- set one before hosting on a
// network you do not control.
//   rejoin_minutes  how long a player who left keeps their place (open menus, camera, zoom):
//                   joining again under the same name within that time picks it up again
//   pause           who may pause and resume: "anyone", "host" or "consensus" (anyone pauses;
//                   the game resumes once everyone who paused has resumed)
//   bans            refused players: IP addresses, or "name:NAME" (managed with dfplex ban)

#include <string>
#include <vector>

namespace dfplex::config {

struct Config {
    int port = 8765;
    std::string bind = "0.0.0.0";
    std::string password;
    int max_players = 8;
    int rejoin_minutes = 10;
    std::string pause = "anyone";
    std::vector<std::string> bans;
};

// Reads the config file (writing the defaults if it does not exist). `note` describes problems.
Config load(std::string &note);
// Replaces the ban list in the config file, keeping every other setting as it is there.
bool save_bans(const std::vector<std::string> &bans, std::string &err);
const char *path();

} // namespace dfplex::config
