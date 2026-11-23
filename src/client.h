#pragma once
// Client side: connect to a dfplex host and show its frames in the viewer screen.

#include <string>

namespace DFHack { class color_ostream; class Plugin; }

namespace dfplex::client {

bool join(const std::string &host, int port, const std::string &name, const std::string &password,
          DFHack::Plugin *plugin, std::string &err);
void leave();
void print_status(DFHack::color_ostream &out);

} // namespace dfplex::client
