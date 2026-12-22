/* Native C++ import-library generator.
 * Scans runtime/ (run it on runtime, not runtime/win32: ntdll lives in runtime/ntdll) for ApiDef registrations {"dll", "name", nargs, fn}
 * and generates MinGW .def + lib<dll>.a import libraries via i686-w64-mingw32-dlltool.
 */
#include "../../src/host_apis.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

int main(int argc, char **argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s <runtime_dir> <out_lib_dir> [dlltool=i686-w64-mingw32-dlltool]\n", argv[0]);
        return 2;
    }
    fs::path src_dir = argv[1];
    fs::path out_dir = argv[2];
    std::string dlltool = (argc > 3) ? argv[3] : "i686-w64-mingw32-dlltool";
    fs::create_directories(out_dir);

    const auto by_dll = fl::scan_host_apis(src_dir.string());

    for (const auto &[dll, syms] : by_dll) {
        std::string stem = dll;
        if (stem.size() > 4 && stem.substr(stem.size() - 4) == ".dll") stem.resize(stem.size() - 4);
        fs::path def_path = out_dir / (stem + ".def");
        fs::path lib_path = out_dir / ("lib" + stem + ".a");

        std::ofstream df(def_path);
        df << "LIBRARY \"" << dll << "\"\nEXPORTS\n";
        for (const auto &s : syms) {
            if (s.nargs >= 0) {
                df << "  " << s.name << "@" << (s.nargs * 4) << "\n";
            } else {
                df << "  " << s.name << "\n";
            }
        }
        df.close();

        std::string cmd = dlltool + " -k -d \"" + def_path.string() + "\" -l \"" + lib_path.string() + "\"";
        if (std::system(cmd.c_str()) != 0) {
            std::fprintf(stderr, "dlltool failed for %s\n", dll.c_str());
            return 1;
        }
        std::printf("generated %s (%zu exports)\n", lib_path.string().c_str(), syms.size());
    }
    return 0;
}
