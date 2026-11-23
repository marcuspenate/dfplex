#include "log.h"

#include <cstdio>
#include <ctime>

namespace dfplex {

void log(const std::string &what) {
    std::time_t t = std::time(nullptr);
    char ts[16] = "";
    if (std::tm *tm = std::localtime(&t))
        std::strftime(ts, sizeof ts, "%H:%M:%S", tm);
    std::fprintf(stderr, "dfplex %s %s\n", ts, what.c_str());
    std::fflush(stderr);
}

} // namespace dfplex
