#include "df_native.h"

#include "Core.h"
#include "VersionInfo.h"

#include <cstdint>
#include <cstring>

namespace dfplex::native {

namespace {

Functions g_fns;
bool g_resolved = false;

struct Expected {
    const char *name;
    uintptr_t addr;
    unsigned char prologue[16];
};

// clang-format off
constexpr Expected kMainInterfaceCtor = {"main_interface::main_interface", 0x1331150,
    {0xf3,0x0f,0x1e,0xfa,0x41,0x57,0x48,0x8d,0x47,0x28,0x66,0x0f,0xef,0xc0,0xba,0x01}};
constexpr Expected kMainInterfaceDtor = {"main_interface::~main_interface", 0x1326500,
    {0xf3,0x0f,0x1e,0xfa,0x41,0x57,0x41,0x56,0x41,0x55,0x41,0x54,0x49,0x89,0xfc,0x55}};
// clang-format on

void *locate(const Expected &e, std::string &err) {
    auto &core = DFHack::Core::getInstance();
    uintptr_t addr = e.addr + core.vinfo->getRebaseDelta();
    if (std::memcmp(reinterpret_cast<const void *>(addr), e.prologue, sizeof(e.prologue)) != 0) {
        err = std::string("prologue mismatch for ") + e.name + " -- unsupported DF binary";
        return nullptr;
    }
    return reinterpret_cast<void *>(addr);
}

} // namespace

bool resolve(std::string &err) {
    if (g_resolved)
        return true;
    auto &core = DFHack::Core::getInstance();
    if (!core.vinfo->hasMD5("4b49f6497477d4e945769b68a50c3561")) {
        err = "unsupported DF binary; dfplex supports Steam DF 53.17 linux64";
        return false;
    }
    Functions f;
    if (!(f.main_interface_ctor = reinterpret_cast<mi_fn>(locate(kMainInterfaceCtor, err))))
        return false;
    if (!(f.main_interface_dtor = reinterpret_cast<mi_fn>(locate(kMainInterfaceDtor, err))))
        return false;
    g_fns = f;
    g_resolved = true;
    return true;
}

const Functions &fns() {
    return g_fns;
}

} // namespace dfplex::native
