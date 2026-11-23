#pragma once
// Client side: a full-screen DFHack screen that shows frames rendered by the host. DF's own
// renderer draws them; this screen only writes the received buffers into the local gps each
// render and forwards input.

#include <cstdint>
#include "screenset.h"

#include <memory>
#include <set>
#include <string>
#include <vector>

#include "df/interface_key.h"

namespace DFHack { class Plugin; }
namespace dfplex::textures { class Map; }

namespace dfplex::viewer {

struct TextureData {
    int64_t host_id;
    int w, h;
    std::vector<uint32_t> rgba;
};

// What feeds a viewer: a network connection, or a file for offline tests.
class Source {
public:
    virtual ~Source() = default;
    // Latest complete frame (shared, immutable) or null if none yet.
    virtual std::shared_ptr<const std::vector<uint8_t>> latest_frame() = 0;
    // Host's gps texture-constant tables, or null if not received yet.
    virtual std::shared_ptr<const std::vector<int64_t>> gps_constants() = 0;
    // Textures received since the last call.
    virtual std::vector<TextureData> take_textures() = 0;
    // Texture ids a frame used that are not available yet.
    virtual void request_textures(const std::vector<int64_t> &host_ids) {}
    // Input typed into the viewer. Return false to let the viewer handle it locally.
    virtual bool forward_input(std::set<df::interface_key> *keys) { return false; }
    // Called every logic tick while the viewer is open (simulation thread).
    virtual void on_logic() {}
    // Human-readable status shown until the first frame arrives / when something fails.
    virtual std::string status() = 0;
    // The source is gone (disconnected); the viewer closes itself.
    virtual bool closed() { return false; }
    // A prompt the host asked to show (empty if none), returned once.
    virtual std::string take_prompt() { return {}; }
    // Text to show over the frame for now (connection trouble, host notices), or empty.
    virtual std::string banner() { return {}; }
    // Changes whenever a new connection starts: textures must be fetched again.
    virtual uint32_t session() { return 0; }
    // This DF's own window, reported every frame (sent to the host when it changes).
    virtual void report_layout(const screenset::Layout &) {}
    // Does the host render this player at their own window size and zoom (F_LAYOUT)?
    virtual bool host_adapts_layout() { return false; }
    // Chat (F_CHAT): whether the host takes it, and sending a line / the chat box state.
    virtual bool host_has_chat() { return false; }
    virtual void send_chat(uint8_t kind, const std::string &text) {}
};

// Pushes the viewer screen on top of whatever is showing. The viewer owns the source.
// `plugin` lets DFHack close the screen if the plugin is unloaded.
bool show(std::shared_ptr<Source> source, DFHack::Plugin *plugin, std::string &err);
bool is_showing();
// Texture-map statistics of the open viewer (empty if none).
std::string stats();
// Opens the chat box in the open viewer (false with a reason if it cannot).
bool open_chat(std::string &err);
// Sends a chat line from the open viewer without the box.
bool say(const std::string &text, std::string &err);
void close();

} // namespace dfplex::viewer
