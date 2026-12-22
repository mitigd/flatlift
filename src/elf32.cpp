#include "image.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>

namespace fl {

namespace {
// Minimal portable ELF32 definitions (no <elf.h> dependency, so this builds on Windows/macOS too).
constexpr uint8_t ELFMAG0 = 0x7f;
constexpr uint8_t ELFCLASS32 = 1;
constexpr uint8_t ELFDATA2LSB = 1;
constexpr uint16_t EM_386 = 3;
constexpr uint32_t PT_LOAD = 1;
constexpr uint32_t PF_X = 1;
constexpr uint32_t SHT_SYMTAB = 2;
constexpr uint32_t SHT_DYNSYM = 11;
constexpr uint32_t SHF_EXECINSTR = 0x4;
constexpr uint8_t STT_FUNC = 2;

struct Elf32_Ehdr {
    uint8_t  e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
};

struct Elf32_Phdr {
    uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
};

struct Elf32_Shdr {
    uint32_t sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize;
};

struct Elf32_Sym {
    uint32_t st_name, st_value, st_size;
    uint8_t  st_info, st_other;
    uint16_t st_shndx;
};

template <typename T>
bool read_at(const std::vector<uint8_t> &buf, size_t off, T &out) {
    if (off + sizeof(T) > buf.size()) return false;
    std::memcpy(&out, buf.data() + off, sizeof(T));
    return true;
}
} // namespace

bool load_elf32(const std::string &path, Image &out, std::string &err) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) {
        err = "cannot open file: " + path;
        return false;
    }
    auto sz = f.tellg();
    if (sz < static_cast<std::streamoff>(sizeof(Elf32_Ehdr))) {
        err = "file too small for ELF32 header";
        return false;
    }
    std::vector<uint8_t> raw(static_cast<size_t>(sz));
    f.seekg(0);
    f.read(reinterpret_cast<char *>(raw.data()), sz);

    Elf32_Ehdr eh{};
    read_at(raw, 0, eh);
    if (eh.e_ident[0] != ELFMAG0 || eh.e_ident[1] != 'E' || eh.e_ident[2] != 'L' || eh.e_ident[3] != 'F') {
        err = "not an ELF file";
        return false;
    }
    if (eh.e_ident[4] != ELFCLASS32 || eh.e_ident[5] != ELFDATA2LSB || eh.e_machine != EM_386) {
        err = "expected 32-bit little-endian x86 (EM_386) ELF";
        return false;
    }

    out = Image{};
    out.path = path;
    out.entry = eh.e_entry;

    uint32_t lo = UINT32_MAX, hi = 0;
    for (uint16_t i = 0; i < eh.e_phnum; ++i) {
        Elf32_Phdr ph{};
        if (!read_at(raw, eh.e_phoff + static_cast<size_t>(i) * eh.e_phentsize, ph)) continue;
        if (ph.p_type != PT_LOAD || ph.p_memsz == 0) continue;
        if (ph.p_offset + ph.p_filesz > raw.size()) {
            err = "PT_LOAD segment exceeds file size";
            return false;
        }
        Segment seg;
        seg.vaddr = ph.p_vaddr;
        seg.memsz = ph.p_memsz;
        seg.filesz = ph.p_filesz;
        seg.flags = ph.p_flags;
        seg.data.assign(raw.begin() + ph.p_offset, raw.begin() + ph.p_offset + ph.p_filesz);
        lo = std::min(lo, ph.p_vaddr);
        hi = std::max(hi, ph.p_vaddr + ph.p_memsz);
        out.segments.push_back(std::move(seg));
    }
    if (out.segments.empty()) {
        err = "no PT_LOAD segments found";
        return false;
    }

    out.base = out.pref_base = lo & ~0xfffu;
    out.end = (hi + 0xfffu) & ~0xfffu;
    out.mem.assign(out.end - out.base, 0);
    for (const auto &seg : out.segments) {
        if (!seg.data.empty()) {
            std::memcpy(out.mem.data() + (seg.vaddr - out.base), seg.data.data(), seg.data.size());
        }
    }

    // Parse section headers for exact code ranges and symbols when present.
    std::vector<Elf32_Shdr> shdrs;
    if (eh.e_shoff && eh.e_shnum) {
        shdrs.resize(eh.e_shnum);
        for (uint16_t i = 0; i < eh.e_shnum; ++i) {
            read_at(raw, eh.e_shoff + static_cast<size_t>(i) * eh.e_shentsize, shdrs[i]);
        }
        for (const auto &sh : shdrs) {
            if ((sh.sh_flags & SHF_EXECINSTR) && sh.sh_addr >= out.base && sh.sh_size > 0) {
                out.code_ranges.push_back({sh.sh_addr, sh.sh_addr + sh.sh_size});
            }
        }
        for (const auto &sh : shdrs) {
            if ((sh.sh_type != SHT_SYMTAB && sh.sh_type != SHT_DYNSYM) || sh.sh_entsize < sizeof(Elf32_Sym)) continue;
            if (sh.sh_link >= shdrs.size()) continue;
            const auto &strsh = shdrs[sh.sh_link];
            size_t count = sh.sh_size / sh.sh_entsize;
            for (size_t k = 0; k < count; ++k) {
                Elf32_Sym sym{};
                if (!read_at(raw, sh.sh_offset + k * sh.sh_entsize, sym)) continue;
                uint8_t type = sym.st_info & 0xf;
                if (type == STT_FUNC && sym.st_value != 0 && out.in_code(sym.st_value)) {
                    std::string name;
                    if (sym.st_name < strsh.sh_size && strsh.sh_offset + sym.st_name < raw.size()) {
                        const char *s = reinterpret_cast<const char *>(raw.data() + strsh.sh_offset + sym.st_name);
                        size_t maxn = std::min<size_t>(256, raw.size() - (strsh.sh_offset + sym.st_name));
                        name.assign(s, strnlen(s, maxn));
                    }
                    if (!name.empty()) out.symbols[sym.st_value] = name;
                }
            }
        }
    }

    // Fallback for stripped binaries without section headers: use PF_X segments.
    if (out.code_ranges.empty()) {
        for (const auto &seg : out.segments) {
            if (seg.flags & PF_X) {
                out.code_ranges.push_back({seg.vaddr, seg.vaddr + seg.filesz});
            }
        }
    }

    // Scan non-code loaded bytes for code pointers (jump tables, vtables, callbacks).
    for (const auto &seg : out.segments) {
        uint32_t start = seg.vaddr;
        uint32_t stop = seg.vaddr + seg.filesz;
        for (uint32_t a = start; a + 4 <= stop; ++a) {
            if (out.in_code(a)) continue;
            uint32_t v = out.u32(a);
            if (out.in_code(v)) {
                out.addr_taken.insert(v);
                if ((a & 3u) == 0) out.addr_taken_aligned.insert(v);
            }
        }
    }

    return true;
}

} // namespace fl
