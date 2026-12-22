#pragma once
// The runtime's host APIs, read from its ApiDef registrations
// ({"dll", "name", nargs, fn}) in the runtime sources. Shared by the lifter's
// unimplemented-import report and flatlift-gen-importlibs.
#include <map>
#include <set>
#include <string>

namespace fl {

struct HostApi {
    std::string name;
    int nargs;  // stdcall argument count, -1 cdecl
    bool operator<(const HostApi &o) const { return name < o.name; }
};

// Lowercase DLL name -> its APIs. Empty when `dir` cannot be read.
std::map<std::string, std::set<HostApi>> scan_host_apis(const std::string &dir);

} // namespace fl
