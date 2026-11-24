#pragma once
// DF's pause and play buttons (top right), drawn per participant. They show what that
// participant asked for -- under the consensus pause policy, whether they hold the game
// paused -- rather than DF's pause flag alone, and the play button is green while the game
// actually runs. Simulation thread only, while a frame is being rendered.

namespace dfplex::buttons {

// Where the buttons were drawn (top-left tile of each 2x2 button; -1 = not on screen).
struct Spots {
    int pause_x = -1, pause_y = -1, play_x = -1, play_y = -1;
};

// Redraws the buttons in the screen being rendered: pause lit if `want_pause`, else play lit
// (green while `running`). Returns where they are, for clicks on them.
Spots draw(bool want_pause, bool running);

enum class Hit { None, Pause, Play };
// Which button tile (x, y) is on.
Hit hit(const Spots &s, int x, int y);

} // namespace dfplex::buttons
