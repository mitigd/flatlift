#include "host_apis.hpp"
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <system_error>

namespace fl {

static std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::map<std::string, std::set<HostApi>> scan_host_apis(const std::string &dir) {
    namespace fs = std::filesystem;
    static const std::regex re(R"RE(\{\s*"([^"]+\.dll)"\s*,\s*"([^"]+)"\s*,\s*(-?\d+)\s*,)RE");
    static const std::regex gdi_re(R"RE(GDI\("([^"]+)",\s*\w+,\s*(\d+)\))RE");
    // A file may register through a local macro, e.g.
    //   #define API(name,n) {"ntdll.dll",#name,n,api_##name}   ...   API(NtSetEvent,2)
    static const std::regex macro_def_re(R"RE(#define\s+(\w+)\(\s*\w+\s*,\s*\w+\s*\)\s*\{\s*"([^"]+)"\s*,\s*#)RE");
    std::map<std::string, std::set<HostApi>> by_dll;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto &ent = *it;
        if (!ent.is_regular_file() || (ent.path().extension() != ".c" && ent.path().extension() != ".cpp")) continue;
        std::ifstream f(ent.path());
        std::string line, macro, macro_dll;
        std::regex macro_use_re;
        while (std::getline(f, line)) {
            std::smatch m;
            if (std::regex_search(line, m, macro_def_re)) {
                macro = m[1].str();
                macro_dll = lower(m[2].str());
                macro_use_re = std::regex("\\b" + macro + "\\(\\s*(\\w+)\\s*,\\s*(\\d+)\\s*\\)");
                continue;
            }
            if (!macro.empty()) {
                for (std::sregex_iterator u(line.begin(), line.end(), macro_use_re), e; u != e; ++u)
                    by_dll[macro_dll].insert({(*u)[1].str(), std::stoi((*u)[2].str())});
            }
            if (std::regex_search(line, m, re))
                by_dll[lower(m[1].str())].insert({m[2].str(), std::stoi(m[3].str())});
            else if (std::regex_search(line, m, gdi_re))
                by_dll["gdi32.dll"].insert({m[1].str(), std::stoi(m[2].str())});
        }
    }
    return by_dll;
}

} // namespace fl
