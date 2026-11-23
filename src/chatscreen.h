#pragma once
// The host's chat box: a small DFHack screen over the fortress (which keeps running and
// drawing underneath) holding a ChatEntry. Players type into their viewer instead.

#include <functional>
#include <string>

namespace DFHack { class Plugin; }

namespace dfplex::chatscreen {

// on_send gets each line typed; on_close runs when the box goes away.
bool show(DFHack::Plugin *plugin, std::function<void(const std::string &)> on_send, std::function<void()> on_close,
          std::string &err);

} // namespace dfplex::chatscreen
