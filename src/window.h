#pragma once
// Local DF window/viewport adjustments, used by the client to match the host's layout (the host
// renders every player's view at its own grid size and zoom).

#include <cstdint>
#include <functional>

namespace dfplex::window {

// DFHack::runOnRenderThread, counted: a callback still queued when the plugin unloads would
// make DF's main thread call into unmapped code, so plugin_shutdown drains them first.
void run_on_render_thread(std::function<void()> fn);
// Waits (up to `timeout_ms`) until every callback queued above has run. Not on the main thread.
void drain_render_thread(int timeout_ms = 2000);

// Asks the OS to resize DF's window to w x h pixels. Runs SDL on DF's main thread; DF then
// handles the resulting resize event itself (recomputing the grid with the simulation paused).
bool request_size(int32_t w, int32_t h);

// Sets the map zoom the way DF does: DF's main thread reallocates the viewports after the
// current render. Call from the simulation thread (e.g. inside a render).
void set_zoom(int32_t zoom_factor);

} // namespace dfplex::window
