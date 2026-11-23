#pragma once
// Timestamped event log to stderr (DF/DFHack write it to stderr.log in the DF folder). Every
// line is flushed, so after a crash the last line shows how far things got. Safe from any
// thread.

#include <string>

namespace dfplex {
void log(const std::string &what);
}
