#pragma once
// cpp-httplib, included first in every translation unit that uses it: on Windows it needs
// winsock2.h before any windows.h (which DFHack headers can pull in) and the Windows 10 API.
#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0A00
#    undef _WIN32_WINNT
#    define _WIN32_WINNT 0x0A00
#  endif
#endif
#include <httplib.h>
