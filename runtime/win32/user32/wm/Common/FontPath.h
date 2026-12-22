#pragma once

// Locating a UI font on the host.
//
// The Windows build could rely on C:\Windows\Fonts always being there. Linux
// distributions disagree on where fonts live -- Debian nests them under
// truetype/<family>/, Arch and Void use /usr/share/fonts/TTF, Fedora uses
// per-family directories -- so a hardcoded list misses on most of them and the
// UI silently loses all text (message boxes included).

#include <string>

// Returns a readable path to a sans-serif TTF/OTF, or an empty string if the
// host really has no usable font. The result is cached after the first call.
namespace User32 {
const std::string& FindSystemFontPath();
} // namespace User32
