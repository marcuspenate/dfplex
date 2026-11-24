#include "buttons.h"

#include "tint.h"

#include "df/global_objects.h"
#include "df/graphic.h"
#include "df/interface_setst.h"

using df::global::gps;

namespace dfplex::buttons {

namespace {

// gps->graphical_interface.texpos_button_small[button][x][y] -- 2x2 tiles each. Indices as
// measured on DF 53.17 (0 and 1 are the settings and help buttons next to them).
constexpr int kPauseLit = 2, kPauseDark = 3, kPlayLit = 4, kPlayDark = 5;
constexpr tint::Rgb kGreen{40, 200, 60};
constexpr float kGreenAmount = 0.6f;

} // namespace

Spots draw(bool want_pause, bool running) {
    Spots s;
    if (!gps || !gps->screentexpos_lower)
        return s;
    auto &b = gps->graphical_interface.texpos_button_small;
    const int w = gps->dimx, h = gps->dimy;
    long *lower = gps->screentexpos_lower;
    for (int x = 0; x + 1 < w; ++x) {
        for (int y = 0; y + 1 < h; ++y) {
            long v = lower[x * h + y];
            if (v == 0)
                continue;
            if (v == b[kPauseLit][0][0] || v == b[kPauseDark][0][0]) {
                s.pause_x = x;
                s.pause_y = y;
            } else if (v == b[kPlayLit][0][0] || v == b[kPlayDark][0][0]) {
                s.play_x = x;
                s.play_y = y;
            }
        }
    }
    auto put = [&](int x, int y, int button, bool green) {
        for (int dx = 0; dx < 2; ++dx)
            for (int dy = 0; dy < 2; ++dy) {
                int64_t tp = b[button][dx][dy];
                lower[(x + dx) * h + (y + dy)] = long(green ? tint::blend(tp, kGreen, kGreenAmount) : tp);
            }
    };
    if (s.pause_x >= 0)
        put(s.pause_x, s.pause_y, want_pause ? kPauseLit : kPauseDark, false);
    if (s.play_x >= 0)
        put(s.play_x, s.play_y, want_pause ? kPlayDark : kPlayLit, !want_pause && running);
    return s;
}

Hit hit(const Spots &s, int x, int y) {
    auto in = [&](int bx, int by) { return bx >= 0 && x >= bx && x <= bx + 1 && y >= by && y <= by + 1; };
    if (in(s.pause_x, s.pause_y))
        return Hit::Pause;
    if (in(s.play_x, s.play_y))
        return Hit::Play;
    return Hit::None;
}

} // namespace dfplex::buttons
