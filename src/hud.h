#pragma once
// The multiplayer HUD the host draws into every participant's frame (and its own window): who
// is playing, whether and why the game is paused, chat, and notices meant for one participant
// ("Only the host can pause the game."). A small block at the bottom right, above DF's toolbar.
// Simulation thread only; draw() with the participant's screen live (inside render).

#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace dfplex::hud {

using Clock = std::chrono::steady_clock;

struct Participant {
    int id = 0; // 0 = host
    std::string name;
    int color = 0; // presence palette index
};

class Board {
public:
    // A chat message from a participant, for everyone.
    void say(const Participant &from, const std::string &text);
    // A system line for everyone ("tester joined").
    void announce(const std::string &text);
    // A system line only participant `to` sees.
    void notify(int to, const std::string &text);

    // Draws the HUD for participant `self`: the status line (players, `status`) and the recent
    // lines they may see. `expanded`: show older lines too (they are typing a message).
    // `warning`: shown just above the status line while it applies (two players editing the
    // same thing).
    void draw(const std::vector<Participant> &players, const std::string &status, const std::string &warning,
              int self, bool expanded, Clock::time_point now) const;

    // Bumped by every new line (players whose view is idle get a fresh frame).
    uint64_t revision() const { return revision_; }

private:
    struct Line {
        Clock::time_point at;
        int to = -1;      // -1: everyone
        int color = -1;   // presence palette index of the speaker; -1: system line
        std::string who;  // speaker ("" for system lines)
        std::string text;
    };
    void add(Line l);
    std::deque<Line> lines_;
    uint64_t revision_ = 0;
};

// How long a line stays on screen (unless expanded).
constexpr auto kLineTime = std::chrono::seconds(20);

} // namespace dfplex::hud
