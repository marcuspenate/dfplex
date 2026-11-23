#pragma once
// Offline tests of the frame pipeline (no networking): the host saves one frame plus the
// textures it needs to a file; a client shows it in the viewer.

#include <string>

namespace DFHack { class color_ostream; class Plugin; }

namespace dfplex::devtools {

bool frame_save(DFHack::color_ostream &out, const std::string &file, std::string &err);
bool frame_show(DFHack::color_ostream &out, const std::string &file, DFHack::Plugin *plugin,
                std::string &err);

// Pushes a real SDL key press/release into DF's event queue (tests DF's full input path).
bool sdl_key(DFHack::color_ostream &out, const std::string &key_name, std::string &err);

} // namespace dfplex::devtools
