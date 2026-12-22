#include "image.hpp"
#include "host_apis.hpp"
#include "overrides.hpp"
#include <cctype>
#include <map>
#include <set>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

static void usage() {
    std::fprintf(stderr,
        "flatlift - static x86-32 -> C11 recompiler (PE32 -> native Windows and Linux x86_64)\n"
        "Usage:\n"
        "  flatlift --info <exe_or_dll>\n"
        "  flatlift --recomp <exe> [--dll <dll> ...] -o <out_dir> [--annotate] [--no-x87-track] [--overrides <dir>]\n"
        "\n"
        "  --overrides <dir>: the port's overrides/ folder, one subfolder per overridden image\n"
        "  (overrides/trespass/video/overrides.txt ...).\n");
}

int main(int argc, char **argv) {
    if (argc < 3) {
        usage();
        return 2;
    }

    std::string mode = argv[1];
    std::string input = argv[2];
    std::string out_dir = "gen";
    std::vector<std::string> dll_paths;
    fl::LiftOptions opts;
    std::string override_dir;

    if (const char *nt = std::getenv("FL_NO_X87_TRACK"); nt && nt[0] && nt[0] != '0') {
        opts.x87_track = false;
    }

    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "-o" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (a == "--dll" && i + 1 < argc) {
            dll_paths.push_back(argv[++i]);
        } else if (a == "--annotate") {
            opts.annotate = true;
        } else if (a == "--no-x87-track") {
            opts.x87_track = false;
        } else if (a == "--overrides" && i + 1 < argc) {
            override_dir = argv[++i];
        } else {
            usage();
            return 2;
        }
    }

    fl::Image img;
    std::string err;
    if (!fl::load_image(input, img, err)) {
        std::fprintf(stderr, "error: %s\n", err.c_str());
        return 1;
    }

    if (mode == "--info") {
        fl::Analysis ana = fl::analyze_image(img);
        std::printf("Image: %s (%s)\n", img.path.c_str(), img.format == fl::Format::Pe32 ? "PE32" : "ELF32");
        std::printf("  entry: 0x%08x  mapped: [0x%08x, 0x%08x) (%u KB)\n",
                    img.entry, img.base, img.end, (img.end - img.base) / 1024);
        std::printf("  segments: %zu  code_ranges: %zu  symbols: %zu  imports: %zu  addr_taken: %zu\n",
                    img.segments.size(), img.code_ranges.size(), img.symbols.size(), img.imports.size(), img.addr_taken.size());
        std::printf("  discovered functions: %zu  instructions: %zu  jump_tables: %zu\n",
                    ana.funcs.size(), ana.insn_count, ana.jump_tables.size());
        if (!img.imports.empty()) {
            std::map<std::string, size_t> by_dll;
            for (const auto &im : img.imports) by_dll[im.dll]++;
            std::printf("  imported DLLs:\n");
            for (const auto &[dll, cnt] : by_dll) std::printf("    %-24s %zu\n", dll.c_str(), cnt);
        }
        if (ana.funcs.size() <= 40) {
            for (const auto &[addr, kind] : ana.funcs) {
                const char *kname = kind == fl::SeedKind::Entry ? "entry"
                                  : kind == fl::SeedKind::Symbol ? "sym"
                                  : kind == fl::SeedKind::Call ? "call" : "data";
                auto sym = img.symbols.find(addr);
                std::printf("    0x%08x  %-5s %s\n", addr, kname, sym != img.symbols.end() ? sym->second.c_str() : "");
            }
        }
        return 0;
    }

    if (mode == "--recomp") {
        std::vector<fl::Image> imgs;
        imgs.push_back(std::move(img));
        uint32_t next_base = 0x10000000u;
        for (const auto &dp : dll_paths) {
            fl::Image dimg;
            if (!fl::load_pe32(dp, dimg, err, next_base)) {
                std::fprintf(stderr, "error loading %s: %s\n", dp.c_str(), err.c_str());
                return 1;
            }
            uint32_t sz = (dimg.end - dimg.base + 0x000fffffu) & ~0x000fffffu;
            next_base += std::max(sz, 0x00100000u);
            imgs.push_back(std::move(dimg));
        }

        // Port overrides: bind each overrides/<image>/.../overrides.txt line, and make sure
        // every routed address is lifted as a function of its own.
        std::vector<fl::HostOverride> host_ovr;
        std::map<uint32_t, std::string> seeds;
        if (!override_dir.empty()) {
            std::vector<fl::OverrideLine> lines;
            if (!fl::load_override_dir(override_dir, lines, err) ||
                !fl::resolve_overrides(imgs, lines, opts.overrides, host_ovr, seeds, err)) {
                std::fprintf(stderr, "error: overrides: %s\n", err.c_str());
                return 1;
            }
            for (const auto &[va, g] : opts.overrides)
                for (auto &im : imgs)
                    if (im.in_image(va)) im.symbols.emplace(va, "ovr_" + g.sym);
            for (const auto &[va, name] : seeds)
                for (auto &im : imgs)
                    if (im.in_image(va)) im.symbols.emplace(va, name);
            std::printf("flatlift: %zu guest override(s), %zu host export(s), %zu table seed(s) from %s\n",
                        opts.overrides.size(), host_ovr.size(), seeds.size(), override_dir.c_str());
        }

        fl::LiftReport rep;
        if (imgs.size() == 1) {
            fl::Analysis a = fl::analyze_image(imgs[0]);
            rep = fl::lift_image(imgs[0], a, out_dir, opts);
        } else {
            rep = fl::lift_images(imgs, out_dir, opts);
        }
        fl::write_overrides_header(out_dir, imgs, opts.overrides, host_ovr);
        {
            std::ofstream ft(out_dir + "/table.c", std::ios::app | std::ios::binary);
            fl::write_port_api_table(ft, host_ovr);
        }
        std::printf("flatlift: lifted %zu functions in %zu chunk(s) (dropped %zu false data seeds, failed %zu) -> %s\n",
                    rep.functions, rep.chunks, rep.dropped_data_seeds, rep.failed, out_dir.c_str());
        if (rep.x87_tracked || rep.x87_fallback) {
            std::printf("flatlift: x87 stack tracking: %zu tracked, %zu fallback\n",
                        rep.x87_tracked, rep.x87_fallback);
            for (const auto &[reason, count] : rep.x87_fallback_by_reason) {
                std::printf("    %4zu  %s\n", count, reason.c_str());
            }
        }
        // Imports that stay on the host (from a DLL that is not lifted) but that neither
        // the runtime nor the port implements: each halts the game if it is ever called.
        {
            auto lower = [](std::string v) {
                for (char &ch : v) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                return v;
            };
            const char *root = std::getenv("FLATLIFT_ROOT");
            const auto host = fl::scan_host_apis(root ? std::string(root) + "/runtime" : FLATLIFT_RUNTIME_DIR);
            std::set<std::pair<std::string, std::string>> ported;
            for (const auto &o : host_ovr) {
                ported.insert({lower(o.dll), o.name});
                if (o.ordinal >= 0) ported.insert({lower(o.dll), "#" + std::to_string(o.ordinal)});
            }
            std::map<std::string, std::set<std::string>> missing; // dll -> names
            for (const auto &im : imgs) {
                for (const auto &slot : im.imports) {
                    if (slot.guest_va) continue;
                    std::string dll = lower(slot.dll);
                    if (ported.count({dll, slot.name})) continue;
                    auto h = host.find(dll);
                    if (h != host.end() && h->second.count({slot.name, 0})) continue;
                    missing[dll].insert(slot.name);
                }
            }
            if (host.empty()) {
                std::printf("flatlift: warning: no runtime APIs found (FLATLIFT_ROOT?); unimplemented imports not checked\n");
            } else if (!missing.empty()) {
                size_t n = 0;
                for (const auto &[d, names] : missing) n += names.size();
                std::printf("flatlift: %zu import(s) nothing implements (they halt if called):\n", n);
                for (const auto &[d, names] : missing) {
                    std::printf("  %s:", d.c_str());
                    for (const auto &nm : names) std::printf(" %s", nm.c_str());
                    std::printf("\n");
                }
            }
        }
        if (!rep.traps_by_reason.empty()) {
            std::printf("  trap sites:\n");
            for (const auto &[reason, count] : rep.traps_by_reason) {
                std::printf("    %4zu  %s\n", count, reason.c_str());
            }
        }
        return rep.failed ? 1 : 0;
    }

    usage();
    return 2;
}
