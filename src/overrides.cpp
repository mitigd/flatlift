#include "overrides.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <ostream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace fl {

static std::string lower(std::string s) {
    for (auto &ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

static std::string c_ident(const std::string &s) {
    std::string r;
    for (unsigned char ch : s) r += std::isalnum(ch) ? static_cast<char>(ch) : '_';
    return r;
}

static std::string hex8(uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "%08x", v);
    return b;
}

static bool parse_uint(const std::string &s, int base, uint32_t &out) {
    if (s.empty()) return false;
    try {
        size_t used = 0;
        unsigned long v = std::stoul(s, &used, base);
        if (used != s.size() || v > 0xffffffffu) return false;
        out = static_cast<uint32_t>(v);
        return true;
    } catch (...) {
        return false;
    }
}

bool load_override_dir(const std::string &dir, std::vector<OverrideLine> &out, std::string &err) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) { err = dir + ": not a directory"; return false; }
    std::vector<fs::path> lists;
    for (const auto &image : fs::directory_iterator(dir, ec)) {
        if (!image.is_directory()) continue;
        for (const auto &e : fs::recursive_directory_iterator(image.path(), ec))
            if (e.is_regular_file() && e.path().filename() == "overrides.txt") lists.push_back(e.path());
    }
    std::sort(lists.begin(), lists.end());
    for (const auto &list : lists) {
        const std::string folder = lower(fs::relative(list, dir).begin()->string());
        std::ifstream f(list);
        std::string text;
        int number = 0;
        while (std::getline(f, text)) {
            ++number;
            auto hash = text.find('#');
            if (hash != std::string::npos) text.resize(hash);
            std::istringstream iss(text);
            std::vector<std::string> tok;
            for (std::string t; iss >> t;) tok.push_back(t);
            if (tok.empty()) continue;
            OverrideLine l;
            l.folder = folder;
            l.where = fs::relative(list, fs::absolute(dir).parent_path()).generic_string() + ":" + std::to_string(number);
            if (tok[0] == "table") {
                uint32_t n = 0;
                if (tok.size() != 3 || tok[1].compare(0, 2, "0x") || !parse_uint(tok[2], 10, n) || !n) {
                    err = l.where + ": expected `table 0x<address> <count>`";
                    return false;
                }
                l.target = tok[1];
                l.table = n;
                out.push_back(l);
                continue;
            }
            l.target = tok[0];
            for (size_t i = 1; i < tok.size(); ++i) {
                uint32_t v = 0;
                if (!tok[i].compare(0, 4, "ord:") && parse_uint(tok[i].substr(4), 10, v)) {
                    l.ordinal = static_cast<int>(v);
                } else if (!tok[i].compare(0, 8, "stdcall:") && parse_uint(tok[i].substr(8), 10, v) && v <= 64) {
                    l.nargs = static_cast<int>(v); l.has_conv = true;
                } else if (tok[i] == "cdecl") {
                    l.nargs = -1; l.has_conv = true;
                } else {
                    err = l.where + ": unknown field '" + tok[i] + "'";
                    return false;
                }
            }
            out.push_back(l);
        }
    }
    return true;
}

static const Image *image_for(const std::vector<Image> &imgs, const std::string &folder) {
    for (const auto &im : imgs) {
        std::string stem = im.name;
        auto dot = stem.rfind('.');
        if (dot != std::string::npos) stem.resize(dot);
        if (stem == folder) return &im;
    }
    return nullptr;
}

bool resolve_overrides(const std::vector<Image> &imgs, const std::vector<OverrideLine> &lines,
                       std::map<uint32_t, GuestOverride> &guest, std::vector<HostOverride> &host,
                       std::map<uint32_t, std::string> &seeds, std::string &err) {
    std::set<std::string> syms;
    for (const auto &l : lines) {
        const Image *im = image_for(imgs, l.folder);
        std::string sym;
        if (l.table) {
            if (!im) { err = l.where + ": a table needs a lifted image; " + l.folder + " is not lifted"; return false; }
            uint32_t at = 0;
            if (!parse_uint(l.target.substr(2), 16, at)) { err = l.where + ": bad address " + l.target; return false; }
            const uint32_t tbl = at - im->pref_base + im->base;
            if (!im->in_image(tbl, 4u * l.table)) { err = l.where + ": table " + l.target + " is not inside " + im->name; return false; }
            for (uint32_t k = 0; k < l.table; ++k) {
                const uint32_t va = im->u32(tbl + 4u * k);
                if (!im->in_code(va)) {
                    err = l.where + ": entry " + std::to_string(k) + " (" + hex8(va) + ") is not in " + im->name + "'s code";
                    return false;
                }
                seeds.emplace(va, c_ident(l.folder) + "_tbl_" + hex8(va - im->base + im->pref_base));
            }
            continue;
        }
        if (!im) {
            // Not lifted: the port supplies this export of a host DLL.
            if (!l.has_conv) {
                err = l.where + ": " + l.target + " is an export of " + l.folder +
                      ".dll, which is not lifted; give its convention (stdcall:<nargs> or cdecl)";
                return false;
            }
            if (!l.target.compare(0, 2, "0x") || !l.target.compare(0, 4, "ord:")) {
                err = l.where + ": " + l.folder + ".dll is not lifted, so name the export it supplies";
                return false;
            }
            HostOverride h{l.folder + ".dll", l.target, l.ordinal, l.nargs, c_ident(l.folder) + "_" + c_ident(l.target), l.where};
            if (!syms.insert(h.sym).second) { err = l.where + ": " + l.target + " is listed twice"; return false; }
            host.push_back(h);
            continue;
        }
        if (l.has_conv) {
            err = l.where + ": " + im->name + " is lifted; its functions keep the guest's own convention, drop the convention field";
            return false;
        }
        uint32_t va = 0;
        const ExportEntry *ee = nullptr;
        if (!l.target.compare(0, 2, "0x")) {
            uint32_t at = 0;
            if (!parse_uint(l.target.substr(2), 16, at)) { err = l.where + ": bad address " + l.target; return false; }
            va = at - im->pref_base + im->base;
            if (!im->in_code(va)) {
                err = l.where + ": " + l.target + " is not in " + im->name + "'s code (image at " + hex8(im->pref_base) + ")";
                return false;
            }
            sym = hex8(at);
        } else if (!l.target.compare(0, 4, "ord:")) {
            uint32_t ord = 0;
            if (!parse_uint(l.target.substr(4), 10, ord)) { err = l.where + ": bad ordinal " + l.target; return false; }
            auto it = im->exports_by_ord.find(ord);
            if (it == im->exports_by_ord.end()) { err = l.where + ": " + im->name + " has no ordinal " + std::to_string(ord); return false; }
            ee = &it->second;
            sym = "ord" + std::to_string(ord);
        } else {
            auto it = im->exports_by_name.find(l.target);
            if (it == im->exports_by_name.end()) { err = l.where + ": " + im->name + " does not export " + l.target; return false; }
            ee = &it->second;
            sym = c_ident(l.target);
        }
        if (ee) {
            if (!ee->forwarder.empty()) {
                err = l.where + ": " + im->name + "!" + l.target + " forwards to " + ee->forwarder + "; override that instead";
                return false;
            }
            va = ee->va;
        }
        GuestOverride g{va, c_ident(l.folder) + "_" + sym, l.where};
        auto [it, fresh] = guest.emplace(va, g);
        if (!fresh) {
            err = l.where + ": " + hex8(va) + " is already routed by " + it->second.where;
            return false;
        }
        if (!syms.insert(g.sym).second) { err = l.where + ": " + l.target + " is listed twice"; return false; }
    }
    return true;
}

void write_overrides_header(const std::string &out_dir, const std::vector<Image> &imgs,
                            const std::map<uint32_t, GuestOverride> &guest,
                            const std::vector<HostOverride> &host) {
    std::ofstream h(out_dir + "/overrides.h", std::ios::binary); // LF on every host
    h << "/* Generated by flatlift from the port's overrides/ folder; do not edit.\n"
         " *\n"
         " * Guest overrides replace a lifted function: every call, export, import and\n"
         " * dispatch of it reaches ovr_*, entered exactly as the function would be\n"
         " * (return address at ESP, arguments above). orig_* is the lifted body; with\n"
         " * the Ctx unchanged it runs as if called in the override's place and returns\n"
         " * for it. Host overrides are exports of a DLL that is not lifted, written like\n"
         " * the runtime's own APIs (ARG(n), return EAX; the runtime pops stdcall\n"
         " * arguments). See runtime/fl_override.h. */\n"
         "#pragma once\n#include \"fl_override.h\"\n\n"
         "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n";
    for (const auto &[va, g] : guest) {
        const Image *owner = nullptr;
        for (const auto &im : imgs) if (im.in_image(va)) owner = &im;
        h << "/* " << (owner ? owner->name : "?") << " 0x" << hex8(owner ? va - owner->base + owner->pref_base : va)
          << " (" << g.where << ") */\n";
        h << "void ovr_" << g.sym << "(Ctx *c);\n";
        h << "void orig_" << g.sym << "(Ctx *c);\n\n";
    }
    for (const auto &o : host) {
        h << "/* " << o.dll << "!" << o.name;
        if (o.ordinal >= 0) h << " (ordinal " << o.ordinal << ")";
        h << ", " << (o.nargs < 0 ? std::string("cdecl") : "stdcall, " + std::to_string(o.nargs) + " args")
          << " (" << o.where << ") */\n";
        h << "uint32_t ovr_" << o.sym << "(Ctx *c);\n\n";
    }
    h << "#ifdef __cplusplus\n}\n#endif\n";
}

void write_port_api_table(std::ostream &ft, const std::vector<HostOverride> &host) {
    if (host.empty()) return;
    ft << "\n/* Host exports supplied by the port (overrides/<dll>/). */\n";
    for (const auto &o : host) ft << "uint32_t ovr_" << o.sym << "(Ctx *c);\n";
    ft << "typedef uint32_t (*FlPortFn)(Ctx *);\n";
    ft << "typedef struct { const char *dll; const char *name; int nargs; FlPortFn fn; } FlPortApi;\n";
    ft << "const FlPortApi fl_port_apis[] = {\n";
    size_t n = 0;
    for (const auto &o : host) {
        ft << "  {\"" << o.dll << "\", \"" << o.name << "\", " << o.nargs << ", ovr_" << o.sym << "},\n";
        ++n;
        if (o.ordinal >= 0) {
            ft << "  {\"" << o.dll << "\", \"#" << o.ordinal << "\", " << o.nargs << ", ovr_" << o.sym << "},\n";
            ++n;
        }
    }
    ft << "};\nconst size_t fl_port_api_count = " << n << "u;\n";
}

} // namespace fl
