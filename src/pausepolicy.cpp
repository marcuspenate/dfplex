#include "pausepolicy.h"

namespace dfplex::pausepolicy {

bool parse(const std::string &s, Policy &out) {
    if (s == "anyone")
        out = Policy::Anyone;
    else if (s == "host")
        out = Policy::Host;
    else if (s == "consensus")
        out = Policy::Consensus;
    else
        return false;
    return true;
}

const char *name(Policy p) {
    switch (p) {
    case Policy::Host: return "host";
    case Policy::Consensus: return "consensus";
    default: return "anyone";
    }
}

std::string Arbiter::holders() const {
    std::string names;
    for (auto &[_, n] : holds_)
        names += (names.empty() ? "" : ", ") + n;
    return names;
}

bool Arbiter::on_toggle(int id, const std::string &who, bool was, std::string &notice) {
    bool want = !was;
    switch (policy_) {
    case Policy::Anyone:
        break;
    case Policy::Host:
        if (id != 0) {
            notice = was ? "Only the host can resume the game." : "Only the host can pause the game.";
            return was;
        }
        break;
    case Policy::Consensus:
        // the pause key holds and lets go of one's own pause
        if (!was) { // pausing: held until they resume
            holds_[id] = who;
            break;
        }
        if (holds_.erase(id)) { // letting go of their own
            if (!holds_.empty()) {
                notice = "Still paused: waiting for " + holders() + " to resume.";
                return true;
            }
            break;
        }
        if (!holds_.empty()) { // paused by others: hold it with them
            holds_[id] = who;
            notice = "You are holding the pause too: the game resumes once " + holders() + " have resumed.";
            return true;
        }
        break; // paused by DF itself: anyone resumes
    }
    if (want)
        paused_by_ = who;
    return want;
}

bool Arbiter::on_button(int id, const std::string &who, bool pause, bool was, std::string &notice) {
    switch (policy_) {
    case Policy::Anyone:
        break;
    case Policy::Host:
        if (id != 0) {
            if (pause != was)
                notice = was ? "Only the host can resume the game." : "Only the host can pause the game.";
            return was;
        }
        break;
    case Policy::Consensus:
        if (pause) {
            bool joining = was && !holds_.empty() && !holds_.count(id);
            holds_[id] = who;
            if (joining)
                notice = "You are holding the pause too: the game resumes once " + holders() + " have resumed.";
            break;
        }
        holds_.erase(id);
        if (!holds_.empty()) {
            notice = "Still paused: waiting for " + holders() + " to resume.";
            return true;
        }
        break;
    }
    if (pause && !was)
        paused_by_ = who;
    return pause;
}

bool Arbiter::on_external(bool paused, std::string &notice) {
    if (paused) {
        paused_by_.clear();
        return true;
    }
    if (policy_ == Policy::Consensus && !holds_.empty()) { // resumed behind a holder's back
        notice = "Still paused: waiting for " + holders() + " to resume.";
        return true;
    }
    return false;
}

std::string Arbiter::describe(bool paused) const {
    if (!paused)
        return {};
    if (policy_ == Policy::Consensus && !holds_.empty())
        return "PAUSED: waiting for " + holders();
    return paused_by_.empty() ? "PAUSED" : "PAUSED by " + paused_by_;
}

} // namespace dfplex::pausepolicy
