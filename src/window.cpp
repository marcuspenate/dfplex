#include "window.h"

#include "log.h"

#include <SDL_events.h>

#include <atomic>
#include <thread>
#include <chrono>

#include "PluginManager.h"
#include "modules/DFSDL.h"

#include "df/enabler.h"
#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/renderer.h"

using df::global::enabler;
using df::global::gps;

namespace dfplex::window {

namespace {
std::atomic<int> g_queued{0};
}

void run_on_render_thread(std::function<void()> fn) {
    ++g_queued;
    DFHack::runOnRenderThread([fn = std::move(fn)] {
        fn();
        --g_queued;
    });
}

void drain_render_thread(int timeout_ms) {
    for (int waited = 0; g_queued.load() > 0 && waited < timeout_ms; waited += 5)
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
}

bool request_size(int32_t w, int32_t h) {
    using set_size_fn = void (*)(void *window, int w, int h);
    using window_id_fn = uint32_t (*)(void *window);
    auto lib = DFHack::DFSDL::obtain_library_handle();
    static set_size_fn set_size = reinterpret_cast<set_size_fn>(DFHack::LookupPlugin(lib, "SDL_SetWindowSize"));
    static window_id_fn window_id = reinterpret_cast<window_id_fn>(DFHack::LookupPlugin(lib, "SDL_GetWindowID"));
    if (!set_size || !window_id || !enabler || !enabler->renderer) {
        dfplex::log("window: cannot resize (SDL functions or renderer not found)");
        return false;
    }
    void *win = enabler->renderer->get_window();
    if (!win) {
        dfplex::log("window: cannot resize (no SDL window)");
        return false;
    }
    dfplex::log("window: resizing to " + std::to_string(w) + "x" + std::to_string(h));
    run_on_render_thread([=] {
        set_size(win, w, h);
        // SDL only reports SDL_WINDOWEVENT_RESIZED for resizes done by the user/window manager,
        // and that is the only event DF reacts to (g_src/enabler.cpp: renderer->resize). Send it,
        // so DF resizes the grid in its own event loop, with the simulation paused.
        SDL_Event e{};
        e.type = SDL_WINDOWEVENT;
        e.window.type = SDL_WINDOWEVENT;
        e.window.windowID = window_id(win);
        e.window.event = SDL_WINDOWEVENT_RESIZED;
        e.window.data1 = w;
        e.window.data2 = h;
        DFHack::DFSDL::DFSDL_PushEvent(&e);
    });
    return true;
}

void set_zoom(int32_t zoom_factor) {
    if (gps->viewport_zoom_factor == zoom_factor)
        return;
    dfplex::log("window: zoom " + std::to_string(gps->viewport_zoom_factor) + " -> " + std::to_string(zoom_factor));
    gps->viewport_zoom_factor = zoom_factor;
    gps->main_thread_requesting_reshape = true; // see g_src/enabler.cpp do_frame()
}

} // namespace dfplex::window
