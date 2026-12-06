#!/bin/sh
# Generates src/gen/gps_layout.h: offsets of the texture-id tables inside DF's `gps`
# (graphicst) that DF's renderer reads directly (floor edges, shadows, shallow water, fog...),
# for both DF builds: Linux (GCC layout) and Windows (MSVC layout).
#
# DFHack does not name these fields, but DF ships the source of its platform layer
# (g_src/), including graphics.h -- the header DF's graphics code is compiled from. We compile
# it with each platform's compiler, have the compiler emit offsetof()/sizeof() as assembly
# constants, and read them back:
#   - Linux: g++ (DF's Linux build is GCC);
#   - Windows: MSVC's cl.exe, from DFHack's Windows build container (the one tools/build-win64
#     uses), with DFHack's Windows SDL headers.
# The field list is taken from g_src/renderer_2d.hpp (every gps.<field> it reads), minus
# per-cell buffers and scalars that are handled separately. Both tables come from the same
# list, in the same order: the host sends values in that order, whatever the client's platform.
#
# Usage: tools/gen_gps_layout.sh [path/to/Dwarf Fortress]   (default: ../df-dev)
# Needs docker and ghcr.io/dfhack/build-env:master (override with BUILD_ENV_IMAGE).
# Never edit src/gen/gps_layout.h by hand; re-run this script.
set -eu
HERE="$(cd "$(dirname "$0")/.." && pwd)"
DF="${1:-$HERE/../df-dev}"
G="$(cd "$DF/g_src" && pwd)"
DFHACK="$(cd "$HERE/../dfhack" && pwd)"
OUT="$HERE/src/gen/gps_layout.h"
CXX="${CXX:-g++-15}"
IMAGE="${BUILD_ENV_IMAGE:-ghcr.io/dfhack/build-env:master}"
EXPECTED_GPS_SIZE=309568   # size of `gps` in DF 53.17's global_table (Linux)

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/zlib/contrib/minizip" && : > "$WORK/zlib/contrib/minizip/unzip.h"

# per-cell buffers, scalars and non-texture fields handled elsewhere (or client-local)
SKIP='^(dimx|dimy|screen|screen_top|tex|texblits|top_in_use|display_background|display_title|force_full_display_count|refresh_buffer_val|screentexpos.*)$'
FIELDS=$(grep -oE 'gps\.[A-Za-z_0-9]+' "$G/renderer_2d.hpp" | sed 's/^gps\.//' | sort -u | grep -vE "$SKIP")

{
  cat <<'EOF'
#include "platform.h"
#include <string.h>
#include <math.h>
#include <iostream>
#include <sstream>
#include <cstdlib>
#include <fstream>
#include <zlib.h>
#include <cassert>
#include "svector.h"
#include "dfhooks.h"
#include "random.h"
#include "endian.h"
#include "files.h"
#include "enabler.h"
#include "textlines.h"
#include "find_files.h"
#include "basics.h"
#include "g_basics.h"
#include "texture_handler.h"
#include "graphics.h"
#include <cstddef>
#include <type_traits>
extern "C" const unsigned long long GPS_SIZE = sizeof(graphicst);
#define F(f) \
  extern "C" const unsigned long long OFF_##f = offsetof(graphicst, f); \
  extern "C" const unsigned long long SIZE_##f = sizeof(((graphicst*)0)->f); \
  extern "C" const unsigned long long ELEM_##f = sizeof(std::remove_all_extents_t<decltype(((graphicst*)0)->f)>); \
  extern "C" const unsigned long long INTEGRAL_##f = std::is_integral_v<std::remove_all_extents_t<decltype(((graphicst*)0)->f)>>;
EOF
  for f in $FIELDS; do echo "F($f)"; done
} > "$WORK/layout.cpp"

# ---- Linux: g++ ----
"$CXX" -std=c++20 -w -O0 -S -iquote "$G" -iquote "$WORK" $(pkg-config --cflags sdl2) \
  -DLINUX_BUILD -D_LINUX -Dunix -o "$WORK/layout.s" "$WORK/layout.cpp"
awk '/^[A-Z]+_[A-Za-z_0-9]+:$/{n=substr($1,1,length($1)-1)} /\.quad/ && n {print n, $2; n=""}' \
  "$WORK/layout.s" > "$WORK/linux.txt"

# ---- Windows: MSVC ----
# DF's Windows build defines WIN32 (platform.h, enabler.h and graphics.h test it). SDL from
# DFHack's Windows SDK zip; SDL_ttf/SDL_image only declare functions (graphicst holds no SDL
# types by value), so the system copies do.
SDLINC=$(ls -d "$DFHACK"/depends/SDL2/SDL2-*/include | tail -1)
mkdir -p "$WORK/sdl/SDL2"
cp "$SDLINC"/*.h "$WORK/sdl/SDL2/"
SYS_SDL=$(pkg-config --variable=includedir sdl2)/SDL2
cp "$SYS_SDL/SDL_ttf.h" "$SYS_SDL/SDL_image.h" "$WORK/sdl/SDL2/"
docker run --rm -e BUILDER_UID="$(id -u)" \
  -v "$WORK":/work -v "$G":/g_src:ro -v "$DFHACK/depends/zlib/include":/zlibinc:ro \
  "$IMAGE" bash -c 'cd /work && cl -nologo -std:c++20 -EHsc -w -c -FAs -Falayout.asm -Folayout.obj \
      -DWIN32 -I"z:/g_src" -I"z:/work" -I"z:/work/sdl" -I"z:/zlibinc" layout.cpp' \
  > "$WORK/cl.log" 2>&1 || { cat "$WORK/cl.log" >&2; echo "error: MSVC compile failed" >&2; exit 1; }
# MASM listing (CRLF): "NAME DQ 000000000004b608H"
tr -d '\r' < "$WORK/layout.asm" |
  awk '$2=="DQ" && $1 ~ /^[A-Z]+_[A-Za-z_0-9]+$/ && $3 ~ /^[0-9a-fA-F]+H$/ {print $1, substr($3, 1, length($3)-1)}' |
  while read -r n h; do echo "$n $((0x$h))"; done > "$WORK/win64.txt"

val() { awk -v k="$2" '$1==k{print $2}' "$WORK/$1.txt"; }

GPS_SIZE_LINUX=$(val linux GPS_SIZE)
GPS_SIZE_WIN64=$(val win64 GPS_SIZE)
if [ "$GPS_SIZE_LINUX" != "$EXPECTED_GPS_SIZE" ]; then
  echo "error: sizeof(graphicst)=$GPS_SIZE_LINUX from $G/graphics.h, expected $EXPECTED_GPS_SIZE" >&2
  echo "       (different DF version? update EXPECTED_GPS_SIZE from DF's global_table)" >&2
  exit 1
fi
if [ -z "$GPS_SIZE_WIN64" ]; then
  echo "error: no sizeof(graphicst) in MSVC's listing" >&2
  exit 1
fi

table() { # platform
  for f in $FIELDS; do
    off=$(val "$1" "OFF_$f"); size=$(val "$1" "SIZE_$f"); elem=$(val "$1" "ELEM_$f"); integral=$(val "$1" "INTEGRAL_$f")
    if [ -z "$off" ] || [ "$integral" != "1" ] || { [ "$elem" != "4" ] && [ "$elem" != "8" ]; }; then
      echo "error: $1 gps.$f is not an integer table (off=$off elem=$elem integral=$integral); update SKIP" >&2
      exit 1
    fi
    echo "    {\"$f\", $off, $((size / elem)), $elem},"
  done
}

{
  echo "// GENERATED by tools/gen_gps_layout.sh from DF's g_src/graphics.h and g_src/renderer_2d.hpp."
  echo "// Do not edit by hand; re-run the script."
  echo "#pragma once"
  echo "#include <cstddef>"
  echo ""
  echo "namespace dfplex::gen {"
  echo ""
  echo "// Texture-id tables in gps that DF's renderer reads directly. Each is a contiguous array"
  echo "// of 'count' integers of 'elem' bytes (texture ids) at 'offset' inside graphicst. Both"
  echo "// platforms list the same tables in the same order."
  echo "struct GpsTexposTable { const char *name; size_t offset; size_t count; size_t elem; };"
  echo ""
  echo "// DF's Linux build (g++)"
  echo "namespace linux64 {"
  echo "constexpr size_t kGraphicstSize = $GPS_SIZE_LINUX;"
  echo "constexpr GpsTexposTable kGpsTexposTables[] = {"
  table linux
  echo "};"
  echo "} // namespace linux64"
  echo ""
  echo "// DF's Windows build (MSVC)"
  echo "namespace win64 {"
  echo "constexpr size_t kGraphicstSize = $GPS_SIZE_WIN64;"
  echo "constexpr GpsTexposTable kGpsTexposTables[] = {"
  table win64
  echo "};"
  echo "} // namespace win64"
  echo ""
  echo "#ifdef _WIN32"
  echo "namespace native = win64;"
  echo "#else"
  echo "namespace native = linux64;"
  echo "#endif"
  echo ""
  echo "} // namespace dfplex::gen"
} > "$WORK/gps_layout.h"
mkdir -p "$(dirname "$OUT")"
cp "$WORK/gps_layout.h" "$OUT"
echo "wrote $OUT ($(echo "$FIELDS" | wc -w) tables; graphicst $GPS_SIZE_LINUX bytes on Linux, $GPS_SIZE_WIN64 on Windows)"
