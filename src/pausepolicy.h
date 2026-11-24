#pragma once
// Who may pause and resume the shared game (config "pause").
//
//   anyone     anyone pauses and resumes (DF's own behaviour; the default)
//   host       only the host pauses and resumes; players' pause key and button do nothing
//   consensus  anyone pauses; the game resumes only once everyone who paused has resumed.
//              Pausing while others hold the game paused holds it too (so a player can step
//              away during someone else's pause). A pause by DF itself -- an announcement,
//              an autosave -- anyone may resume.
//
// The host decides after each toggle: the participant's input already flipped DF's pause flag,
// and on_toggle() says what it must be. Pure logic (no DF access), simulation thread only.

#include <map>
#include <string>
#include <vector>

namespace dfplex::pausepolicy {

enum class Policy { Anyone, Host, Consensus };

bool parse(const std::string &s, Policy &out);
const char *name(Policy p);

class Arbiter {
public:
    void set_policy(Policy p) { policy_ = p; holds_.clear(); }
    Policy policy() const { return policy_; }

    // Participant `id` (0 = host) flipped the pause flag from `was` to `!was`. Returns the
    // pause flag to apply; `notice` gets an explanation for them when their toggle is undone.
    bool on_toggle(int id, const std::string &who, bool was, std::string &notice);
    // The pause flag changed without anyone's input (DF paused by itself, another tool, a click
    // dfplex does not see). Returns the pause flag to apply (consensus keeps the game paused
    // while anyone holds it; `notice` then says who it is waiting for).
    bool on_external(bool paused, std::string &notice);
    // A participant left: they no longer hold the game paused.
    void forget(int id) { holds_.erase(id); }

    // For the status line: "" while running, else e.g. "PAUSED by tester" or
    // "PAUSED: waiting for tester, p3 to resume".
    std::string describe(bool paused) const;

private:
    std::string holders() const; // "tester, p3"
    Policy policy_ = Policy::Anyone;
    std::map<int, std::string> holds_; // consensus: who has paused and not resumed yet
    std::string paused_by_;           // who paused last ("" = DF itself)
};

} // namespace dfplex::pausepolicy
