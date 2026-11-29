#pragma once
// Settings: dfhack-config/dfplex.json (created with defaults on first use).
//   { "port": 8765, "bind": "0.0.0.0", "password": "", "max_players": 8,
//     "rejoin_minutes": 10, "pause": "anyone", "bans": [], "host_name": "host",
//     "join": { "address": "", "name": "", "password": "" } }
// An empty password lets anyone who can reach the port join -- set one before hosting on a
// network you do not control.
//   rejoin_minutes  how long a player who left keeps their place (open menus, camera, zoom):
//                   joining again under the same name within that time picks it up again
//   pause           who may pause and resume: "anyone", "host" or "consensus" (anyone pauses;
//                   the game resumes once everyone who paused has resumed; pausing while
//                   others hold it paused holds it too)
//   bans            refused players: IP addresses, or "name:NAME" (managed with dfplex ban)
//   host_name       the host's name as everyone sees it (cursor, chat, pause notices, the
//                   player list); players cannot join under it (nor as "host")
//   join            the last game this DF joined successfully (saved on each successful join;
//                   the defaults of gui/dfplex and of a plain `dfplex join`): address is
//                   HOST or HOST:PORT, HOST a name or an IP address

#include <string>
#include <vector>

namespace dfplex::config {

struct Join {
    std::string address, name, password;
};

struct Config {
    int port = 8765;
    std::string bind = "0.0.0.0";
    std::string password;
    int max_players = 8;
    int rejoin_minutes = 10;
    std::string pause = "anyone";
    std::vector<std::string> bans;
    std::string host_name = "host";
    Join join;
};

// Reads the config file (writing the defaults if it does not exist). `note` describes problems.
Config load(std::string &note);
// Replaces the ban list in the config file, keeping every other setting as it is there. Any thread.
bool save_bans(const std::vector<std::string> &bans, std::string &err);
// Replaces the last-join entry likewise. Any thread.
bool save_join(const Join &join, std::string &err);
const char *path();

} // namespace dfplex::config
