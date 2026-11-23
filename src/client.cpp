#include "net.h" // first: winsock2 before windows.h

#include "client.h"

#include "log.h"

#include <utility>

#include "codec.h"
#include "frame.h"
#include "protocol.h"
#include "textures.h"
#include "viewer.h"

#include "ColorText.h"

#include "df/enabler.h"
#include "df/global_objects.h"
#include "df/graphic.h"


#include <atomic>
#include <condition_variable>
#include <deque>
#include <chrono>
#include <mutex>
#include <thread>

using df::global::enabler;
using df::global::gps;

namespace dfplex::client {

namespace {

class NetSource : public viewer::Source {
public:
    NetSource(std::string host, int port, std::string name, std::string password)
        : host_(std::move(host)), port_(port), name_(std::move(name)), password_(std::move(password)) {
        // Read on the simulation thread (join runs with the core suspended).
        base_ = textures::base_count();
        dimx_ = gps->dimx;
        dimy_ = gps->dimy;
        zoom_ = gps->viewport_zoom_factor;
        status_ = "connecting to " + host_ + ":" + std::to_string(port_) + " ...";
    }
    ~NetSource() override { stop(); }

    void start() { thread_ = std::thread([this] { run(); }); }
    // Called on DF's thread when the viewer goes away: only signals. The reader thread notices
    // within its 1 s read timeout and closes the socket itself (see send() for why).
    void stop() {
        stopping_ = true;
        out_cv_.notify_all();
        if (thread_.joinable())
            thread_.join();
    }

    // ---- viewer::Source ----
    std::shared_ptr<const std::vector<uint8_t>> latest_frame() override {
        std::lock_guard<std::mutex> lk(mu_);
        return frame_;
    }
    std::shared_ptr<const std::vector<int64_t>> gps_constants() override {
        std::lock_guard<std::mutex> lk(mu_);
        return consts_;
    }
    std::vector<viewer::TextureData> take_textures() override {
        std::lock_guard<std::mutex> lk(mu_);
        return std::move(textures_);
    }
    void request_textures(const std::vector<int64_t> &ids) override {
        proto::Writer w(proto::C_TEXREQ);
        w.put(uint32_t(ids.size()));
        for (auto id : ids)
            w.put(id);
        send(w);
    }
    bool forward_input(std::set<df::interface_key> *keys) override {
        if (!connected_)
            return false; // let Esc close the viewer while connecting / after a failure
        proto::Input in = snapshot_input();
        for (auto k : *keys)
            in.keys.push_back(int32_t(k));
        send_input(in);
        // consume locally so this DF does nothing else with the click/text
        enabler->mouse_lbut = enabler->mouse_rbut = enabler->mouse_mbut = 0;
        enabler->last_text_input[0] = 0;
        return true;
    }
    void on_logic() override {
        if (!connected_)
            return;
        // hover: report mouse movement even without clicks or keys (~30 Hz)
        auto now = std::chrono::steady_clock::now();
        if (gps->mouse_x == last_mx_ && gps->mouse_y == last_my_ &&
            enabler->mouse_lbut_down == last_down_)
            return;
        if (now - last_move_ < std::chrono::milliseconds(33))
            return;
        last_move_ = now;
        // Position and held buttons only. Click-pending flags and text belong to the feed()
        // that DF calls right after logic() in the same loop pass; sending them here too
        // would deliver every click twice.
        proto::Input in = snapshot_input();
        in.lbut = in.rbut = in.mbut = 0;
        in.text.clear();
        send_input(in);
    }
    std::string status() override {
        std::lock_guard<std::mutex> lk(mu_);
        return status_;
    }
    bool closed() override { return false; }
    bool host_adapts_layout() override { return (features_.load() & proto::F_LAYOUT) != 0; }
    void report_layout(const screenset::Layout &l) override {
        if (!connected_ || !host_adapts_layout() || l == sent_layout_)
            return;
        sent_layout_ = l;
        proto::Writer w(proto::C_LAYOUT);
        w.put(l.dimx).put(l.dimy).put(l.pixel_x).put(l.pixel_y).put(l.tile_x).put(l.tile_y);
        send(w);
        dfplex::log("client: my window is " + l.str());
    }
    std::string take_prompt() override {
        std::lock_guard<std::mutex> lk(mu_);
        return std::exchange(prompt_, std::string());
    }

    std::string describe() {
        std::lock_guard<std::mutex> lk(mu_);
        return status_ + " (" + std::to_string(frames_) + " frames, " + std::to_string(bytes_ / 1024) +
               " KB received, " + std::to_string(textures_total_) + " textures, " +
               std::to_string(resyncs_) + " resyncs, " + std::to_string(queued_) + " msgs queued, " +
               std::to_string(sent_) + " sent)";
    }

private:
    proto::Input snapshot_input() {
        proto::Input in;
        in.mouse_x = gps->mouse_x;
        in.mouse_y = gps->mouse_y;
        in.precise_x = gps->precise_mouse_x;
        in.precise_y = gps->precise_mouse_y;
        in.lbut = enabler->mouse_lbut;
        in.rbut = enabler->mouse_rbut;
        in.mbut = enabler->mouse_mbut;
        in.lbut_down = enabler->mouse_lbut_down;
        in.rbut_down = enabler->mouse_rbut_down;
        in.mbut_down = enabler->mouse_mbut_down;
        in.tracking = enabler->tracking_on;
        in.text = reinterpret_cast<const char *>(enabler->last_text_input.data());
        last_mx_ = in.mouse_x;
        last_my_ = in.mouse_y;
        last_down_ = in.lbut_down;
        return in;
    }
    void send_input(const proto::Input &in) {
        proto::Writer w(proto::C_INPUT);
        in.write(w);
        send(w);
    }
    // Queues a message for the connection's writer thread. httplib must never run on DF's own
    // threads: its WebSocket client keeps a thread_local std::random_device for masking keys,
    // and a thread_local with a destructor on DF's never-ending simulation thread pins this
    // plugin in memory for good (unload/reload would silently keep running the old code).
    void send(const proto::Writer &w) {
        {
            std::lock_guard<std::mutex> lk(out_mu_);
            if (outq_.size() > 1024)
                return; // connection is not draining; drop rather than grow without bound
            outq_.push_back(w.data());
            ++queued_;
        }
        out_cv_.notify_one();
    }
    void writer_loop() {
        for (;;) {
            std::deque<std::string> batch;
            {
                std::unique_lock<std::mutex> lk(out_mu_);
                out_cv_.wait(lk, [&] { return stopping_ || !outq_.empty(); });
                if (stopping_ && outq_.empty())
                    return;
                batch.swap(outq_);
            }
            std::lock_guard<std::mutex> lk(send_mu_);
            for (auto &m : batch)
                if (ws_ && ws_->send(m.data(), m.size()))
                    ++sent_;
        }
    }
    void set_status(const std::string &s) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (status_ == s)
                return;
            status_ = s;
        }
        dfplex::log("client: " + s);
    }
    // first message of each kind from the host, for the log
    bool seen_frame_ = false, seen_textures_ = false, seen_consts_ = false;

    void run() {
        dfplex::log("client: connecting to " + host_ + ":" + std::to_string(port_) + " as '" + name_ +
                    "' (protocol " + std::to_string(proto::kVersion) + ", texture base " + std::to_string(base_) +
                    ", grid " + std::to_string(dimx_) + "x" + std::to_string(dimy_) + ", zoom " +
                    std::to_string(zoom_) + ")");
        httplib::ws::WebSocketClient ws("ws://" + host_ + ":" + std::to_string(port_) + proto::kPath);
        ws.set_connection_timeout(5);
        ws.set_tcp_nodelay(true);
        if (!ws.connect()) {
            set_status("could not connect to " + host_ + ":" + std::to_string(port_) + "  (Esc: close)");
            return;
        }
        ws.set_read_timeout(1);
        {
            std::lock_guard<std::mutex> lk(send_mu_);
            ws_ = &ws;
        }
        std::thread writer([this] { writer_loop(); });
        proto::Writer hello(proto::C_HELLO);
        hello.put(proto::kVersion).put(base_).put(dimx_).put(dimy_).put(zoom_).str(name_).str(password_);
        send(hello);

        std::vector<uint8_t> raw, tmp;
        std::string msg;
        while (!stopping_) {
            auto res = ws.read(msg);
            if (res == httplib::ws::Timeout)
                continue;
            if (res == httplib::ws::Fail) {
                set_status("disconnected from host  (Esc: close)");
                break;
            }
            if (res != httplib::ws::Binary || msg.empty())
                continue;
            {
                std::lock_guard<std::mutex> lk(mu_);
                bytes_ += msg.size();
            }
            proto::Reader r(msg);
            switch (r.type()) {
            case proto::S_WELCOME: {
                r.get<uint16_t>();
                set_status(r.str());
                uint32_t features = r.get<uint32_t>(); // absent from older hosts: 0
                features_ = r.ok() ? features : 0;
                dfplex::log(std::string("client: host renders me at ") +
                            (features_ & proto::F_LAYOUT ? "my own window size" : "its window size"));
                connected_ = true;
                break;
            }
            case proto::S_REJECT:
                set_status("host refused: " + r.str() + "  (Esc: close)");
                connected_ = false;
                stopping_ = true;
                break;
            case proto::S_GPSCONST: {
                uint32_t n = r.get<uint32_t>();
                auto v = std::make_shared<std::vector<int64_t>>(n);
                for (auto &x : *v)
                    x = r.get<int64_t>();
                if (r.ok()) {
                    std::lock_guard<std::mutex> lk(mu_);
                    consts_ = v;
                }
                if (!seen_consts_)
                    dfplex::log("client: got " + std::to_string(n) + " gps texture constants" +
                                (r.ok() ? "" : " (malformed)"));
                seen_consts_ = true;
                break;
            }
            case proto::S_FRAME: {
                uint32_t seq = r.get<uint32_t>();
                uint8_t is_delta = r.get<uint8_t>();
                uint32_t raw_size = r.get<uint32_t>();
                size_t n;
                const uint8_t *z = r.rest(n);
                // Always acknowledge (the host waits for it before sending more); if this
                // frame could not be used, ask for a full one instead of a delta.
                bool usable = r.ok() && codec::decompress(z, n, raw_size, tmp) &&
                              (!is_delta || raw.size() == tmp.size());
                if (usable) {
                    if (is_delta)
                        codec::xor_bytes(raw.data(), raw.data(), tmp.data(), raw.size());
                    else
                        raw = tmp;
                    std::lock_guard<std::mutex> lk(mu_);
                    frame_ = std::make_shared<const std::vector<uint8_t>>(raw);
                    ++frames_;
                } else {
                    raw.clear();
                    std::lock_guard<std::mutex> lk(mu_);
                    ++resyncs_;
                }
                if (!seen_frame_ || !usable)
                    dfplex::log("client: frame " + std::to_string(seq) + (is_delta ? " (delta) " : " (key) ") +
                                std::to_string(raw_size) + " bytes" +
                                (usable ? "" : " UNUSABLE, asking for a keyframe"));
                seen_frame_ = true;
                proto::Writer ack(proto::C_ACK);
                ack.put(seq).put(uint8_t(!usable));
                send(ack);
                break;
            }
            case proto::S_TEXTURES: {
                uint32_t n = r.get<uint32_t>();
                struct Meta { int64_t id; int32_t w, h; };
                std::vector<Meta> meta(n);
                for (auto &m : meta) {
                    m.id = r.get<int64_t>();
                    m.w = r.get<int32_t>();
                    m.h = r.get<int32_t>();
                }
                uint32_t raw_size = r.get<uint32_t>();
                size_t zn;
                const uint8_t *z = r.rest(zn);
                if (!r.ok() || !codec::decompress(z, zn, raw_size, tmp))
                    break;
                std::vector<viewer::TextureData> got;
                size_t off = 0;
                for (auto &m : meta) {
                    size_t bytes = size_t(m.w) * m.h * 4;
                    if (off + bytes > tmp.size())
                        break;
                    viewer::TextureData t{m.id, m.w, m.h, std::vector<uint32_t>(size_t(m.w) * m.h)};
                    std::memcpy(t.rgba.data(), tmp.data() + off, bytes);
                    off += bytes;
                    if (m.w > 0 && m.h > 0)
                        got.push_back(std::move(t));
                }
                if (!seen_textures_)
                    dfplex::log("client: first texture batch, " + std::to_string(got.size()) + " of " +
                                std::to_string(n) + " usable");
                seen_textures_ = true;
                std::lock_guard<std::mutex> lk(mu_);
                textures_total_ += got.size();
                for (auto &t : got)
                    textures_.push_back(std::move(t));
                break;
            }
            case proto::S_NOTICE: {
                uint8_t kind = r.get<uint8_t>();
                std::string text = r.str();
                if (r.ok() && kind == proto::N_LEAVE_PROMPT) {
                    dfplex::log("client: host notice: " + text);
                    std::lock_guard<std::mutex> lk(mu_);
                    prompt_ = text;
                }
                break;
            }
            default:
                break;
            }
        }
        connected_ = false;
        stopping_ = true;
        out_cv_.notify_all();
        writer.join();
        std::lock_guard<std::mutex> lk(send_mu_);
        ws_ = nullptr;
        ws.close(); // on this thread, never DF's
    }

    std::string host_;
    int port_;
    std::string name_;
    std::string password_;
    int64_t base_;
    int32_t dimx_, dimy_, zoom_;

    std::thread thread_;
    std::atomic<bool> stopping_{false}, connected_{false};
    std::string prompt_; // guarded by mu_: pending host notice to show (take_prompt)
    std::atomic<uint32_t> features_{0};
    screenset::Layout sent_layout_; // DF thread only (report_layout)
    std::mutex send_mu_; // guards ws_ (used by the writer thread; reset when run() ends)
    httplib::ws::WebSocketClient *ws_ = nullptr;
    std::mutex out_mu_;  // guards outq_
    std::condition_variable out_cv_;
    std::deque<std::string> outq_;
    std::atomic<uint64_t> sent_{0}, queued_{0};

    std::mutex mu_; // guards everything below
    std::string status_;
    std::shared_ptr<const std::vector<uint8_t>> frame_;
    std::shared_ptr<const std::vector<int64_t>> consts_;
    std::vector<viewer::TextureData> textures_;
    uint64_t frames_ = 0, bytes_ = 0, textures_total_ = 0, resyncs_ = 0;

    // simulation thread only (input)
    int32_t last_mx_ = -1, last_my_ = -1;
    int8_t last_down_ = 0;
    std::chrono::steady_clock::time_point last_move_;
};

std::weak_ptr<NetSource> g_source;

} // namespace

bool join(const std::string &host, int port, const std::string &name, const std::string &password,
          DFHack::Plugin *plugin, std::string &err) {
    if (viewer::is_showing()) {
        err = "already connected (dfplex leave first)";
        return false;
    }
    auto src = std::make_shared<NetSource>(host, port, name, password);
    if (!viewer::show(src, plugin, err))
        return false;
    g_source = src;
    src->start();
    return true;
}

void leave() {
    viewer::close();
}

void print_status(DFHack::color_ostream &out) {
    if (auto s = g_source.lock())
        out.print("client: {}; viewer: {}\n", s->describe(), viewer::stats());
    else
        out.print("client: not connected\n");
}

} // namespace dfplex::client
