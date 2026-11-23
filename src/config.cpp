#include "config.h"

#include "json/json.h"

#include <filesystem>
#include <fstream>

namespace dfplex::config {

const char *path() { return "dfhack-config/dfplex.json"; }

Config load(std::string &note) {
    Config c;
    note.clear();
    std::ifstream in(path());
    if (!in) {
        Json::Value v;
        v["port"] = c.port;
        v["bind"] = c.bind;
        v["password"] = c.password;
        v["max_players"] = c.max_players;
        std::ofstream out(path());
        if (out)
            out << v;
        return c;
    }
    Json::Value v;
    Json::CharReaderBuilder b;
    std::string errs;
    if (!Json::parseFromStream(b, in, &v, &errs) || !v.isObject()) {
        note = std::string("cannot parse ") + path() + ": " + errs + " (using defaults)";
        return c;
    }
    c.port = v.get("port", c.port).asInt();
    c.bind = v.get("bind", c.bind).asString();
    c.password = v.get("password", c.password).asString();
    c.max_players = v.get("max_players", c.max_players).asInt();
    return c;
}

} // namespace dfplex::config
