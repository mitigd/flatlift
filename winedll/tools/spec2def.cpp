/* Native C++20 Wine .spec -> MinGW .def converter.
 * Usage: flatlift-spec2def <dll_name> <input.spec> <output.def> [--syms <nm_file>]
 */
#include <cctype>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

static std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) a++;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) b--;
    return s.substr(a, b - a);
}

static int count_stdcall_bytes(const std::string &args_str) {
    std::istringstream iss(args_str);
    std::string tok;
    int bytes = 0;
    while (iss >> tok) {
        if (tok == "int64" || tok == "double" || tok == "int128") bytes += 8;
        else bytes += 4;
    }
    return bytes;
}

int main(int argc, char **argv) {
    if (argc < 4) {
        std::fprintf(stderr, "usage: %s <dll_name> <input.spec> <output.def> [--syms <nm_file>]\n", argv[0]);
        return 2;
    }
    std::string dll_name = argv[1];
    std::string spec_path = argv[2];
    std::string def_path = argv[3];

    bool filter_syms = false;
    std::set<std::string> defined_syms;
    if (argc >= 6 && std::string(argv[4]) == "--syms") {
        filter_syms = true;
        std::ifstream sf(argv[5]);
        std::string line;
        while (std::getline(sf, line)) {
            // nm -g --defined-only format: "<addr> T _Foo@4"
            std::istringstream iss(line);
            std::string a, t, sym;
            if (iss >> a >> t >> sym) {
                if (t == "T" || t == "D" || t == "R" || t == "B") {
                    if (!sym.empty() && sym[0] == '_') sym = sym.substr(1);
                    defined_syms.insert(sym);
                }
            }
        }
    }

    std::ifstream in(spec_path);
    if (!in) { std::fprintf(stderr, "cannot open %s\n", spec_path.c_str()); return 1; }
    std::ofstream out(def_path);
    out << "LIBRARY \"" << dll_name << "\"\nEXPORTS\n";

    std::string line;
    std::set<std::string> emitted;
    size_t n_direct = 0, n_fwd = 0, n_skip = 0;

    while (std::getline(in, line)) {
        auto hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        line = trim(line);
        if (line.empty()) continue;

        std::istringstream iss(line);
        std::string ord_tok, conv;
        if (!(iss >> ord_tok >> conv)) continue;
        if (conv == "stub" || conv == "extern" || conv == "equate" || conv == "pascal") continue;

        // Parse optional flags (-arch=..., -import, -private, -norelay, -ret64, -noname, etc.)
        bool skip = false;
        bool is_import = false;
        std::string tok;
        while (iss >> tok) {
            if (tok[0] != '-') break;
            if (tok.rfind("-arch=", 0) == 0) {
                if (tok.find("i386") == std::string::npos && tok.find("win32") == std::string::npos) skip = true;
            } else if (tok == "-import") {
                is_import = true;
            } else if (tok == "-noname") {
                skip = true;
            }
        }
        if (skip || tok.empty()) continue;

        // tok starts with export name, possibly followed by "(args...)"
        std::string rest;
        std::getline(iss, rest);
        std::string full = tok + rest;
        auto lp = full.find('(');
        std::string exp_name, args_str, target;
        if (lp != std::string::npos) {
            exp_name = trim(full.substr(0, lp));
            auto rp = full.find(')', lp);
            if (rp == std::string::npos) continue;
            args_str = full.substr(lp + 1, rp - lp - 1);
            target = trim(full.substr(rp + 1));
        } else {
            std::istringstream fiss(full);
            fiss >> exp_name >> target;
        }
        if (exp_name.empty() || exp_name == "@" || emitted.count(exp_name)) continue;

        int stdcall_bytes = (conv == "stdcall") ? count_stdcall_bytes(args_str) : -1;

        // Forwarder: target contains '.' (e.g. NTDLL.RtlAllocateHeap or kernelbase.WriteFile)
        if (!target.empty() && target.find('.') != std::string::npos) {
            out << "  " << exp_name << " = " << target << "\n";
            emitted.insert(exp_name);
            n_fwd++;
            continue;
        }

        // -import in kernel32.spec means forward to kernelbase.<exp_name>
        if (is_import && dll_name == "kernel32.dll") {
            std::string fwd_sym = target.empty() ? exp_name : target;
            out << "  " << exp_name << " = kernelbase." << fwd_sym << "\n";
            emitted.insert(exp_name);
            n_fwd++;
            continue;
        }

        std::string impl = target.empty() ? exp_name : target;
        std::string decorated = (stdcall_bytes >= 0) ? (impl + "@" + std::to_string(stdcall_bytes)) : impl;

        if (filter_syms && !defined_syms.count(decorated) && !defined_syms.count(impl)) {
            n_skip++;
            continue;
        }

        if (decorated == exp_name) {
            out << "  " << exp_name << "\n";
        } else if (impl == exp_name && (defined_syms.count(decorated) || (!filter_syms && stdcall_bytes >= 0))) {
            out << "  " << decorated << "\n";
        } else if (defined_syms.count(decorated) || (!filter_syms && stdcall_bytes >= 0)) {
            out << "  " << exp_name << " = " << decorated << "\n";
        } else {
            out << "  " << exp_name << " = " << impl << "\n";
        }
        emitted.insert(exp_name);
        n_direct++;
    }

    std::printf("spec2def(%s): %zu direct exports, %zu forwarders, %zu skipped\n",
                dll_name.c_str(), n_direct, n_fwd, n_skip);
    return 0;
}
