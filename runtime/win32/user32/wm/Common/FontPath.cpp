#include "FontPath.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <vector>

namespace User32 {
namespace {

bool IsReadable(const std::string& path) {
    if (path.empty()) return false;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fclose(f);
        return true;
    }
    return false;
}

bool HasFontExtension(const std::filesystem::path& path) {
    std::string ext = path.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return ext == ".ttf" || ext == ".otf";
}

std::string SearchFontRoots() {
    // Ordered by preference: a regular-weight sans-serif reads best at UI sizes.
    static const char* kPreferred[] = {
        "DejaVuSans.ttf", "LiberationSans-Regular.ttf", "NotoSans-Regular.ttf",
        "FreeSans.ttf", "Arimo-Regular.ttf", "Cantarell-Regular.otf",
    };
    static const char* kRoots[] = {
        "/usr/share/fonts", "/usr/local/share/fonts", "/usr/share/fonts/truetype",
        "/run/host/fonts", "/app/share/fonts",
    };

    std::vector<std::string> roots;
    for (const char* r : kRoots) roots.emplace_back(r);
    if (const char* home = std::getenv("HOME")) {
        roots.emplace_back(std::string(home) + "/.local/share/fonts");
        roots.emplace_back(std::string(home) + "/.fonts");
    }

    std::string anyFont;
    for (const std::string& root : roots) {
        std::error_code ec;
        if (!std::filesystem::is_directory(root, ec)) continue;

        // Two passes so a preferred face anywhere under this root beats an
        // arbitrary one that merely sorts earlier.
        for (const char* want : kPreferred) {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root, std::filesystem::directory_options::skip_permission_denied, ec);
                 it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (!it->is_regular_file(ec)) continue;
                if (it->path().filename() == want) return it->path().string();
            }
        }
        if (anyFont.empty()) {
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root, std::filesystem::directory_options::skip_permission_denied, ec);
                 it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
                if (ec) break;
                if (!it->is_regular_file(ec)) continue;
                if (HasFontExtension(it->path())) { anyFont = it->path().string(); break; }
            }
        }
    }
    return anyFont;
}

std::string Resolve() {
    // Explicit candidates first: cheap, and lets the guest's own Windows font
    // directory win when one has been mounted.
    static const char* kCandidates[] = {
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/tahoma.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "arial.ttf",
    };
    for (const char* c : kCandidates) {
        if (IsReadable(c)) return c;
    }
    return SearchFontRoots();
}

} // namespace

const std::string& FindSystemFontPath() {
    static const std::string cached = Resolve();
    return cached;
}
} // namespace User32
