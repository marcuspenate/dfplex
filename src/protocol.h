#pragma once
// Wire protocol between a dfplex host and a dfplex client (both DF + DFHack + dfplex).
// Transport: one WebSocket per player at ws://HOST:PORT/dfplex. Every message is a binary
// frame starting with a one-byte type. All integers little-endian (x86-64 / arm64 hosts).
//
// client -> host
//   C_HELLO     u16 version, i64 texture_base, i32 dimx, i32 dimy, i32 zoom, str name, str password
//   C_ACK       u32 seq, u8 need_keyframe       frame `seq` handled; host may send the next.
//                                               need_keyframe: client lost delta sync, send full
//   C_TEXREQ    u32 n, n x i64 host texture id
//   C_INPUT     Input (see below)
//   C_LAYOUT    i32 dimx, dimy, pixel_x, pixel_y, tile_x, tile_y
//                                               the client's window; a host with F_LAYOUT renders
//                                               this player at that size (sent after hello and
//                                               whenever the window changes)
//   C_CHAT      u8 kind, str text               kind 0: a chat line (or a /command) from the
//                                               player; 1: they opened the chat box, 2: closed it
//                                               (the host shows them more history meanwhile)
// host -> client
//   S_WELCOME   u16 version, str message, [u32 features]   (features absent = 0)
//                                               F_LAYOUT: per-player window size and zoom
//                                               F_CHAT: takes C_CHAT
//   S_REJECT    str reason                      (connection closes)
//   S_GPSCONST  u32 n, n x i64                  gps texture-constant tables (gpsconst.h)
//   S_FRAME     u32 seq, u8 delta, u32 raw_size, zlib(bytes)
//                                               raw = frame.h layout; if delta, XOR with the
//                                               previous raw frame of this connection
//   S_TEXTURES  u32 n, n x (i64 id, i32 w, i32 h), u32 raw_size, zlib(all RGBA32 pixels)
//   S_NOTICE    u8 kind, str text               kind 1 = leave prompt: the player tried to
//                                               open a host-only menu (options: save, settings,
//                                               quit); the client offers to leave instead.
//                                               kind 2 = banner: shown over the frame until
//                                               replaced; empty text removes it.
//                                               Clients ignore unknown message types and kinds.
//
// Sessions: a player is identified by name (case-insensitive). Connecting under a name that is
// already connected replaces that connection (S_REJECT to the old one); a player who left gets
// their UI state back if they join again within the host's rejoin time. Clients reconnect by
// themselves when a connection drops, but never after S_REJECT.

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dfplex::proto {

constexpr uint16_t kVersion = 2;
constexpr int kDefaultPort = 8765;
constexpr const char *kPath = "/dfplex";

enum Type : uint8_t {
    C_HELLO = 1,
    C_ACK = 2,
    C_TEXREQ = 3,
    C_INPUT = 4,
    C_LAYOUT = 5,
    C_CHAT = 6,
    S_WELCOME = 101,
    S_REJECT = 102,
    S_GPSCONST = 103,
    S_FRAME = 104,
    S_TEXTURES = 105,
    S_NOTICE = 106,
};

enum Features : uint32_t {
    F_LAYOUT = 1u << 0,
    F_CHAT = 1u << 1,
};

enum ChatKind : uint8_t {
    CHAT_LINE = 0,
    CHAT_OPENED = 1,
    CHAT_CLOSED = 2,
};

enum NoticeKind : uint8_t {
    N_LEAVE_PROMPT = 1,
    N_BANNER = 2,
};

class Writer {
public:
    explicit Writer(Type t) { buf_.push_back(char(t)); }
    template <class T> Writer &put(T v) {
        buf_.append(reinterpret_cast<const char *>(&v), sizeof(T));
        return *this;
    }
    Writer &bytes(const void *p, size_t n) {
        buf_.append(static_cast<const char *>(p), n);
        return *this;
    }
    Writer &str(const std::string &s) {
        put(uint32_t(s.size()));
        return bytes(s.data(), s.size());
    }
    const std::string &data() const { return buf_; }
    std::string &data() { return buf_; }

private:
    std::string buf_;
};

class Reader {
public:
    explicit Reader(const std::string &m) : p_(reinterpret_cast<const uint8_t *>(m.data())), end_(p_ + m.size()) {}
    Type type() { return Type(get<uint8_t>()); }
    template <class T> T get() {
        T v{};
        if (size_t(end_ - p_) < sizeof(T)) {
            ok_ = false;
            return v;
        }
        std::memcpy(&v, p_, sizeof(T));
        p_ += sizeof(T);
        return v;
    }
    std::string str() {
        uint32_t n = get<uint32_t>();
        if (!ok_ || size_t(end_ - p_) < n) {
            ok_ = false;
            return {};
        }
        std::string s(reinterpret_cast<const char *>(p_), n);
        p_ += n;
        return s;
    }
    const uint8_t *rest(size_t &n) {
        n = size_t(end_ - p_);
        return p_;
    }
    bool ok() const { return ok_; }

private:
    const uint8_t *p_, *end_;
    bool ok_ = true;
};

// One input event from a client's DF: the interface keys its own keybindings produced, plus
// mouse and text state at that moment.
struct Input {
    std::vector<int32_t> keys; // df::interface_key values
    int32_t mouse_x = -1, mouse_y = -1;                 // tile
    int32_t precise_x = -1, precise_y = -1;             // pixel
    uint8_t lbut = 0, rbut = 0, mbut = 0;               // click pending
    uint8_t lbut_down = 0, rbut_down = 0, mbut_down = 0; // held
    uint8_t tracking = 0;
    std::string text; // enabler->last_text_input

    void write(Writer &w) const {
        w.put(uint32_t(keys.size()));
        for (auto k : keys)
            w.put(k);
        w.put(mouse_x).put(mouse_y).put(precise_x).put(precise_y);
        w.put(lbut).put(rbut).put(mbut).put(lbut_down).put(rbut_down).put(mbut_down).put(tracking);
        w.str(text);
    }
    bool read(Reader &r) {
        uint32_t n = r.get<uint32_t>();
        if (n > 4096)
            return false;
        keys.resize(n);
        for (auto &k : keys)
            k = r.get<int32_t>();
        mouse_x = r.get<int32_t>();
        mouse_y = r.get<int32_t>();
        precise_x = r.get<int32_t>();
        precise_y = r.get<int32_t>();
        lbut = r.get<uint8_t>();
        rbut = r.get<uint8_t>();
        mbut = r.get<uint8_t>();
        lbut_down = r.get<uint8_t>();
        rbut_down = r.get<uint8_t>();
        mbut_down = r.get<uint8_t>();
        tracking = r.get<uint8_t>();
        text = r.str();
        return r.ok();
    }
};

} // namespace dfplex::proto
