#pragma once
// Port function overrides: overrides/<image>/<concern>/overrides.txt.
//
// <image> names what is overridden: a lifted image's basename without extension
// (trespass for trespass.exe, msvcrt for msvcrt.dll), or a DLL that is not
// lifted, whose exports the port then supplies on the host (comctl32). Below it
// the porter splits by concern (video/, audio/, files/ ...); every overrides.txt
// under an image folder routes into that image. Lines:
//
//   lifted image:   0x004012a0           a function at the image's own address
//                   ExportName           an export of the image
//                   ord:17               an export by ordinal
//                   table 0x00409338 32  lift every entry of a code-pointer table as a
//                                        function (no override: for tables the analyser
//                                        cannot see, such as one inside .text)
//   host DLL:       Name [ord:17] (stdcall:<nargs> | cdecl)
//
// '#' starts a comment.
#include "image.hpp"
#include <string>
#include <vector>

namespace fl {

struct OverrideLine {
    std::string folder;  // image folder name, lowercase
    std::string target;  // as written
    int ordinal = -1;
    int nargs = 0;       // host: stdcall argument count, -1 cdecl
    bool has_conv = false;
    uint32_t table = 0;  // `table <addr> <count>`: the entry count; target is the address
    std::string where;   // file:line
};

struct HostOverride {
    std::string dll;     // comctl32.dll
    std::string name;    // InitCommonControls
    int ordinal = -1;
    int nargs = 0;
    std::string sym;     // comctl32_InitCommonControls
    std::string where;
};

bool load_override_dir(const std::string &dir, std::vector<OverrideLine> &out, std::string &err);

// Binds the lines to the images (folder == image basename) or to host DLLs.
// `table` lines add their entries to `seeds`: address -> a name to lift it under.
bool resolve_overrides(const std::vector<Image> &imgs, const std::vector<OverrideLine> &lines,
                       std::map<uint32_t, GuestOverride> &guest, std::vector<HostOverride> &host,
                       std::map<uint32_t, std::string> &seeds, std::string &err);

// gen/overrides.h: the prototypes port code implements and calls.
void write_overrides_header(const std::string &out_dir, const std::vector<Image> &imgs,
                            const std::map<uint32_t, GuestOverride> &guest,
                            const std::vector<HostOverride> &host);

// table.c tail: fl_port_apis[], the host exports the port supplies.
void write_port_api_table(std::ostream &ft, const std::vector<HostOverride> &host);

} // namespace fl
