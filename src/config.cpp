#include "config.h"

#include "json/json.h"

#include <filesystem>
#include <fstream>
#include <mutex>

namespace dfplex::config {

const char *path() { return "dfhack-config/dfplex.json"; }

namespace {

std::mutex g_file_mu; // read-modify-write of the file (the host and the client save from different threads)

Json::Value join_json(const Join &j) {
    Json::Value v(Json::objectValue);
    v["address"] = j.address;
    v["name"] = j.name;
    v["password"] = j.password;
    return v;
}

bool read_json(Json::Value &v, std::string &err) {
    std::ifstream in(path());
    if (!in) {
        v = Json::Value(Json::objectValue);
        return true;
    }
    Json::CharReaderBuilder b;
    std::string errs;
    if (!Json::parseFromStream(b, in, &v, &errs) || !v.isObject()) {
        err = std::string("cannot parse ") + path() + ": " + errs;
        return false;
    }
    return true;
}

bool write_json(const Json::Value &v, std::string &err) {
    std::ofstream out(path());
    if (!out) {
        err = std::string("cannot write ") + path();
        return false;
    }
    out << v;
    return bool(out);
}

} // namespace

Config load(std::string &note) {
    Config c;
    note.clear();
    if (!std::filesystem::exists(path())) {
        Json::Value v;
        v["port"] = c.port;
        v["bind"] = c.bind;
        v["password"] = c.password;
        v["max_players"] = c.max_players;
        v["rejoin_minutes"] = c.rejoin_minutes;
        v["pause"] = c.pause;
        v["bans"] = Json::Value(Json::arrayValue);
        v["host_name"] = c.host_name;
        v["join"] = join_json(c.join);
        std::string err;
        write_json(v, err);
        return c;
    }
    Json::Value v;
    std::string err;
    if (!read_json(v, err)) {
        note = err + " (using defaults)";
        return c;
    }
    c.port = v.get("port", c.port).asInt();
    c.bind = v.get("bind", c.bind).asString();
    c.password = v.get("password", c.password).asString();
    c.max_players = v.get("max_players", c.max_players).asInt();
    c.rejoin_minutes = v.get("rejoin_minutes", c.rejoin_minutes).asInt();
    c.pause = v.get("pause", c.pause).asString();
    c.host_name = v.get("host_name", c.host_name).asString();
    if (v.isMember("bans") && v["bans"].isArray())
        for (auto &b : v["bans"])
            if (b.isString() && !b.asString().empty())
                c.bans.push_back(b.asString());
    if (v.isMember("join") && v["join"].isObject()) {
        auto &j = v["join"];
        c.join.address = j.get("address", "").asString();
        c.join.name = j.get("name", "").asString();
        c.join.password = j.get("password", "").asString();
    }
    return c;
}

bool save_bans(const std::vector<std::string> &bans, std::string &err) {
    std::lock_guard<std::mutex> lk(g_file_mu);
    Json::Value v;
    if (!read_json(v, err))
        return false;
    Json::Value list(Json::arrayValue);
    for (auto &b : bans)
        list.append(b);
    v["bans"] = list;
    return write_json(v, err);
}

bool save_join(const Join &join, std::string &err) {
    std::lock_guard<std::mutex> lk(g_file_mu);
    Json::Value v;
    if (!read_json(v, err))
        return false;
    v["join"] = join_json(join);
    return write_json(v, err);
}

} // namespace dfplex::config
