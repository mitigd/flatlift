#include "image.hpp"
#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>

namespace fl {

namespace {
uint16_t rd16(const std::vector<uint8_t> &b, size_t o) {
    if (o + 2 > b.size()) return 0;
    return static_cast<uint16_t>(b[o] | (b[o + 1] << 8));
}

uint32_t rd32(const std::vector<uint8_t> &b, size_t o) {
    if (o + 4 > b.size()) return 0;
    return static_cast<uint32_t>(b[o]) |
           (static_cast<uint32_t>(b[o + 1]) << 8) |
           (static_cast<uint32_t>(b[o + 2]) << 16) |
           (static_cast<uint32_t>(b[o + 3]) << 24);
}

std::string lower_str(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string cstr_at(const Image &img, uint32_t va) {
    if (!img.in_image(va)) return {};
    const char *p = reinterpret_cast<const char *>(img.ptr(va));
    size_t maxn = std::min<size_t>(256, img.end - va);
    return std::string(p, strnlen(p, maxn));
}
} // namespace

bool load_pe32(const std::string &path, Image &out, std::string &err, uint32_t rebase_to) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) { err = "cannot open file: " + path; return false; }
    auto sz = f.tellg();
    if (sz < 0x100) { err = "file too small for PE32"; return false; }
    std::vector<uint8_t> raw(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char *>(raw.data()), sz);

    if (raw[0] != 'M' || raw[1] != 'Z') { err = "not a PE file (missing MZ)"; return false; }
    uint32_t pe_off = rd32(raw, 0x3c);
    if (pe_off + 24 > raw.size() || std::memcmp(raw.data() + pe_off, "PE\0\0", 4) != 0) {
        err = "invalid PE signature";
        return false;
    }

    uint16_t machine = rd16(raw, pe_off + 4);
    uint16_t nsec    = rd16(raw, pe_off + 6);
    uint16_t optsz   = rd16(raw, pe_off + 20);
    uint16_t chars   = rd16(raw, pe_off + 22);
    if (machine != 0x014c) { err = "expected x86-32 PE32 (machine 0x014c)"; return false; }

    size_t opt = pe_off + 24;
    if (opt + optsz > raw.size() || rd16(raw, opt) != 0x010b) {
        err = "expected PE32 optional header (magic 0x010b)";
        return false;
    }

    uint32_t entry_rva   = rd32(raw, opt + 16);
    uint32_t orig_base   = rd32(raw, opt + 28);
    uint32_t sec_align   = rd32(raw, opt + 32);
    uint32_t size_of_img = rd32(raw, opt + 56);
    uint32_t size_of_hdr = rd32(raw, opt + 60);
    uint32_t num_rva     = rd32(raw, opt + 92);
    if (sec_align == 0) sec_align = 0x1000;

    uint32_t base = rebase_to ? rebase_to : orig_base;
    uint32_t delta = base - orig_base;

    out = Image{};
    out.format = Format::Pe32;
    out.path = path;
    auto slash = path.find_last_of("/\\");
    out.name = lower_str(slash == std::string::npos ? path : path.substr(slash + 1));
    out.is_dll = (chars & 0x2000u) != 0;
    out.base = base;
    out.pref_base = orig_base;
    out.end  = base + ((size_of_img + 0xfffu) & ~0xfffu);
    out.entry = entry_rva ? (base + entry_rva) : 0;
    out.mem.assign(out.end - out.base, 0);

    // Copy headers
    size_t hdr_copy = std::min<size_t>({size_of_hdr, raw.size(), out.mem.size()});
    std::memcpy(out.mem.data(), raw.data(), hdr_copy);

    // Map sections
    size_t sec_off = opt + optsz;
    for (uint16_t i = 0; i < nsec; ++i) {
        size_t s = sec_off + static_cast<size_t>(i) * 40;
        if (s + 40 > raw.size()) break;
        uint32_t vs    = rd32(raw, s + 8);
        uint32_t va    = rd32(raw, s + 12);
        uint32_t rawsz = rd32(raw, s + 16);
        uint32_t rawp  = rd32(raw, s + 20);
        uint32_t ch    = rd32(raw, s + 36);

        uint32_t span = vs ? ((vs + sec_align - 1u) / sec_align * sec_align) : rawsz;
        uint32_t copy_n = std::min(rawsz, span);
        /* CNT_UNINITIALIZED_DATA (.bss), or PointerToRawData == 0: no file bytes. */
        if ((ch & 0x00000080u) || rawp == 0) copy_n = 0;
        if (copy_n && rawp < raw.size() && va < out.mem.size()) {
            copy_n = std::min<uint32_t>(copy_n, static_cast<uint32_t>(raw.size() - rawp));
            copy_n = std::min<uint32_t>(copy_n, static_cast<uint32_t>(out.mem.size() - va));
            std::memcpy(out.mem.data() + va, raw.data() + rawp, copy_n);
        }

        Segment seg;
        seg.vaddr = base + va;
        seg.memsz = std::max(vs, rawsz);
        seg.filesz = copy_n;
        seg.flags = ((ch & 0x20000000u) ? 1u : 0u) | ((ch & 0x80000000u) ? 2u : 0u) | ((ch & 0x40000000u) ? 4u : 0u);
        out.segments.push_back(std::move(seg));

        if ((ch & 0x20000000u) || (ch & 0x00000020u)) {
            uint32_t code_sz = std::max(vs, copy_n);
            if (code_sz > 0) out.code_ranges.push_back({base + va, base + va + code_sz});
        }
    }

    auto dir_rva = [&](uint32_t idx) -> uint32_t {
        return idx < num_rva ? rd32(raw, opt + 96 + idx * 8) : 0;
    };
    auto dir_sz = [&](uint32_t idx) -> uint32_t {
        return idx < num_rva ? rd32(raw, opt + 96 + idx * 8 + 4) : 0;
    };

    // Apply base relocations if rebased.
    if (delta != 0) {
        uint32_t rel_rva = dir_rva(5), rel_sz = dir_sz(5);
        uint32_t cur = base + rel_rva;
        uint32_t stop = cur + rel_sz;
        while (cur + 8 <= stop && out.in_image(cur, 8)) {
            uint32_t page_rva = out.u32(cur);
            uint32_t blk_sz   = out.u32(cur + 4);
            if (blk_sz < 8) break;
            for (uint32_t o = 8; o + 2 <= blk_sz; o += 2) {
                uint16_t e = static_cast<uint16_t>(out.u8(cur + o) | (out.u8(cur + o + 1) << 8));
                uint8_t type = e >> 12;
                uint16_t off = e & 0x0fffu;
                if (type == 3) { // IMAGE_REL_BASED_HIGHLOW
                    uint32_t p = base + page_rva + off;
                    if (out.in_image(p, 4)) {
                        uint32_t v = out.u32(p) + delta;
                        std::memcpy(out.mem.data() + (p - base), &v, 4);
                    }
                }
            }
            cur += blk_sz;
        }
    }

    // Export directory (index 0)
    if (uint32_t exp_rva = dir_rva(0), exp_sz = dir_sz(0); exp_rva && out.in_image(base + exp_rva, 40)) {
        uint32_t ea = base + exp_rva;
        uint32_t nfuncs = out.u32(ea + 20);
        uint32_t nnames = out.u32(ea + 24);
        uint32_t fn_tbl = base + out.u32(ea + 28);
        uint32_t nm_tbl = base + out.u32(ea + 32);
        uint32_t od_tbl = base + out.u32(ea + 36);
        uint32_t ord_base = out.u32(ea + 16);

        std::map<uint32_t, std::string> idx_name;
        for (uint32_t i = 0; i < nnames; ++i) {
            if (!out.in_image(nm_tbl + i * 4, 4) || !out.in_image(od_tbl + i * 2, 2)) break;
            uint32_t nrva = out.u32(nm_tbl + i * 4);
            uint16_t oidx = static_cast<uint16_t>(out.u8(od_tbl + i * 2) | (out.u8(od_tbl + i * 2 + 1) << 8));
            idx_name[oidx] = cstr_at(out, base + nrva);
        }
        for (uint32_t i = 0; i < nfuncs; ++i) {
            if (!out.in_image(fn_tbl + i * 4, 4)) break;
            uint32_t frva = out.u32(fn_tbl + i * 4);
            if (!frva) continue;
            uint32_t ord = ord_base + i;
            auto it = idx_name.find(i);
            std::string ename = (it != idx_name.end()) ? it->second : "";
            ExportEntry ee;
            if (frva >= exp_rva && frva < exp_rva + exp_sz) {
                ee.forwarder = cstr_at(out, base + frva);
            } else {
                ee.va = base + frva;
                if (out.in_code(ee.va)) {
                    out.symbols[ee.va] = !ename.empty() ? ename : ("ord_" + std::to_string(ord));
                }
            }
            out.exports_by_ord[ord] = ee;
            if (!ename.empty()) out.exports_by_name[ename] = ee;
        }
    }

    // Import directory (index 1)
    if (uint32_t imp_rva = dir_rva(1); imp_rva && out.in_image(base + imp_rva, 20)) {
        for (uint32_t desc = base + imp_rva; out.in_image(desc, 20); desc += 20) {
            uint32_t oft_rva  = out.u32(desc + 0);
            uint32_t name_rva = out.u32(desc + 12);
            uint32_t ft_rva   = out.u32(desc + 16);
            if (!name_rva && !ft_rva) break;
            std::string dll = lower_str(cstr_at(out, base + name_rva));
            uint32_t thunk_rva = oft_rva ? oft_rva : ft_rva;
            for (uint32_t k = 0; out.in_image(base + thunk_rva + k * 4, 4) && out.in_image(base + ft_rva + k * 4, 4); ++k) {
                uint32_t tv = out.u32(base + thunk_rva + k * 4);
                if (tv == 0) break;
                ImportSlot slot;
                slot.slot_va = base + ft_rva + k * 4;
                slot.dll = dll;
                if (tv & 0x80000000u) {
                    slot.ordinal = tv & 0xffffu;
                    slot.name = "#" + std::to_string(slot.ordinal);
                } else {
                    slot.name = cstr_at(out, base + tv + 2);
                }
                out.import_slots.insert(slot.slot_va);
                out.imports.push_back(std::move(slot));
            }
        }
    }

    // Scan non-code loaded sections for code pointers (jump tables, vtables, callbacks).
    for (const auto &seg : out.segments) {
        if (seg.flags & 1u) continue; // skip executable sections
        uint32_t start = seg.vaddr;
        uint32_t stop  = seg.vaddr + seg.filesz;
        for (uint32_t a = start; a + 4 <= stop; ++a) {
            uint32_t v = out.u32(a);
            if (out.in_code(v)) {
                out.addr_taken.insert(v);
                if ((a & 3u) == 0) out.addr_taken_aligned.insert(v);
            }
        }
    }

    return true;
}

bool load_image(const std::string &path, Image &out, std::string &err, uint32_t rebase_to) {
    std::ifstream f(path, std::ios::binary);
    if (!f) { err = "cannot open file: " + path; return false; }
    uint8_t magic[4] = {};
    f.read(reinterpret_cast<char *>(magic), 4);
    if (magic[0] == 'M' && magic[1] == 'Z') return load_pe32(path, out, err, rebase_to);
    if (magic[0] == 0x7f && magic[1] == 'E' && magic[2] == 'L' && magic[3] == 'F') return load_elf32(path, out, err);
    err = "unknown binary format (expected PE32 or ELF32)";
    return false;
}

} // namespace fl
