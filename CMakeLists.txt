# DFPlex for Dwarf Fortress 53.x (Steam) -- external DFHack plugin.
# Port of DFPlex by white-rabbit (Zlib), https://github.com/white-rabbit-dfplex/dfplex
project(dfplex)

set(DFPLEX_SOURCES
    src/dfplex.cpp
    src/typescan.cpp
    src/df_native.cpp
    src/uistate.cpp
    src/uivalid.cpp
    src/textures.cpp
    src/frame.cpp
    src/gpsconst.cpp
    src/viewer.cpp
    src/devtools.cpp
    src/codec.cpp
    src/host.cpp
    src/client.cpp
    src/window.cpp
    src/config.cpp
    src/presence.cpp
    src/chatentry.cpp
    src/chatscreen.cpp
    src/hud.cpp
    src/log.cpp
    src/pausepolicy.cpp
    src/buttons.cpp
    src/tint.cpp
    src/screenset.cpp
)

dfhack_plugin(dfplex ${DFPLEX_SOURCES} LINK_LIBRARIES lua jsoncpp_static ${ZLIB_LIBRARIES})
target_include_directories(dfplex PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${SDL2_INCLUDE_DIRS})
target_include_directories(dfplex SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cpp-httplib" ${ZLIB_INCLUDE_DIRS})
target_compile_features(dfplex PRIVATE cxx_std_20)
# the in-game window (Ctrl-Shift-M)
install(FILES scripts/gui/dfplex.lua DESTINATION ${DFHACK_DATA_DESTINATION}/scripts/gui)
# Inline-function statics (std::regex inside cpp-httplib, shared_ptr) become STB_GNU_UNIQUE
# symbols by default, which make glibc refuse to ever unload the plugin: `unload`/`load` then
# silently keeps running the old copy. Hot reloading needs them off.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_compile_options(dfplex PRIVATE -fno-gnu-unique)
endif()
if(MSVC)
    target_compile_options(dfplex PRIVATE /bigobj /Z7) # /Z7 like DFHack BUILD_PDBS: /Zi fails under Wine (C1902)
    # a PDB for dfplex alone (DFHack's BUILD_PDBS would rebuild everything), keeping release
    # linking, so Windows crash offsets map to source lines
    target_link_options(dfplex PRIVATE /DEBUG /OPT:REF /OPT:ICF /MAP)
endif()
# Debug aid: AddressSanitizer build of the plugin. DF must then be started with the matching
# libasan preloaded (see tools/rundf-asan).
option(DFPLEX_ASAN "Build dfplex with AddressSanitizer" OFF)
if(DFPLEX_ASAN)
    target_compile_options(dfplex PRIVATE -fsanitize=address -fno-omit-frame-pointer -Wno-maybe-uninitialized)
    target_link_options(dfplex PRIVATE -fsanitize=address)
endif()

if(INSTALL_DATA_FILES)
    install(DIRECTORY web/ DESTINATION ${DFHACK_DATA_DESTINATION}/data/dfplex/web)
endif()
