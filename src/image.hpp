#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fl {

enum class Format : uint8_t {
    Elf32,
    Pe32,
};

struct Segment {
    uint32_t vaddr = 0;
    uint32_t memsz = 0;
    uint32_t filesz = 0;
    uint32_t flags = 0; // bit 0 = X, bit 1 = W, bit 2 = R
    std::vector<uint8_t> data;
};

struct CodeRange {
    uint32_t lo = 0;
    uint32_t hi = 0;
};

struct ImportSlot {
    uint32_t slot_va = 0;
    uint32_t guest_va = 0; // non-zero when resolved to another lifted guest image
    std::string dll;
    std::string name; // "#ordinal" if imported by ordinal
    uint32_t ordinal = 0;
};

struct ExportEntry {
    uint32_t va = 0;       // 0 if forwarder
    std::string forwarder; // e.g. "MSVCRT.__set_app_type"
};

enum class SeedKind : uint8_t {
    Entry,
    Symbol,
    Call,
    Data,
};

// Format-agnostic flat 32-bit guest image (PE32 or ELF32).
struct Image {
    Format format = Format::Pe32;
    std::string path;
    std::string name; // lowercase basename
    bool is_dll = false;
    uint32_t entry = 0;
    uint32_t base = 0;
    uint32_t pref_base = 0; // the PE's own ImageBase; base differs when a DLL is rebased
    uint32_t end = 0;
    std::vector<uint8_t> mem; // flat [base, end)
    std::vector<Segment> segments;
    std::vector<CodeRange> code_ranges;
    std::map<uint32_t, std::string> symbols;
    std::map<std::string, ExportEntry> exports_by_name;
    std::map<uint32_t, ExportEntry> exports_by_ord;
    std::vector<ImportSlot> imports;
    std::set<uint32_t> import_slots;
    std::set<uint32_t> addr_taken;
    std::set<uint32_t> addr_taken_aligned;

    bool in_image(uint32_t a, uint32_t n = 1) const {
        if (a < base || n == 0) return false;
        uint64_t hi = static_cast<uint64_t>(a) + n;
        return hi <= end;
    }

    bool in_code(uint32_t a) const {
        for (const auto &r : code_ranges) {
            if (a >= r.lo && a < r.hi) return true;
        }
        return false;
    }

    // [a, a+n) overlaps a section that is both executable and writable: code the
    // program patches at run time (Trespasser's "SelfMod" rasterizers).
    bool in_writable_code(uint32_t a, uint32_t n) const {
        for (const auto &s : segments) {
            if ((s.flags & 3u) != 3u) continue;
            if (a < s.vaddr + s.memsz && a + n > s.vaddr) return true;
        }
        return false;
    }

    const uint8_t *ptr(uint32_t a) const {
        return mem.data() + (a - base);
    }

    uint8_t u8(uint32_t a) const {
        return mem[a - base];
    }

    uint32_t u32(uint32_t a) const {
        const uint8_t *p = ptr(a);
        return static_cast<uint32_t>(p[0]) |
               (static_cast<uint32_t>(p[1]) << 8) |
               (static_cast<uint32_t>(p[2]) << 16) |
               (static_cast<uint32_t>(p[3]) << 24);
    }
};

/* A call to a `pop r32; ret` stub (Watcom data-after-call idiom) stores the
 * return address in r32 and then returns from the caller. Returns the r32
 * number (Capstone order eax..edi as 0..7) or -1. `pop esp` is excluded. */
inline int pop_ret_stub_reg(const Image &img, uint32_t target) {
    if (!img.in_code(target) || !img.in_image(target, 2)) return -1;
    uint8_t op = img.u8(target);
    if (op < 0x58 || op > 0x5f || op == 0x5c || img.u8(target + 1) != 0xc3) return -1;
    return op - 0x58;
}

/* Undocumented x87 register forms that CPUs execute as a documented instruction
 * but Capstone does not decode (some compilers emit `DC D8` = fcomp st(0) to pop
 * the stack). Writes the documented two bytes, same length, and returns true. */
inline bool x87_alias_canonical(const uint8_t *p, size_t avail, uint8_t out[2]) {
    if (avail < 2 || p[1] < 0xc0) return false;
    const uint8_t op = p[0], reg = static_cast<uint8_t>((p[1] >> 3) & 7u), i = static_cast<uint8_t>(p[1] & 7u);
    if (op == 0xdc && reg == 2) { out[0] = 0xd8; out[1] = static_cast<uint8_t>(0xd0 + i); return true; } /* FCOM2  -> fcom st(i)  */
    if (op == 0xdc && reg == 3) { out[0] = 0xd8; out[1] = static_cast<uint8_t>(0xd8 + i); return true; } /* FCOMP3 -> fcomp st(i) */
    if (op == 0xde && reg == 2) { out[0] = 0xd8; out[1] = static_cast<uint8_t>(0xd8 + i); return true; } /* FCOMP5 -> fcomp st(i) */
    if ((op == 0xdd || op == 0xdf) && reg == 1) { out[0] = 0xd9; out[1] = static_cast<uint8_t>(0xc8 + i); return true; } /* FXCH4/7 */
    if ((op == 0xd9 && reg == 3) || (op == 0xdf && (reg == 2 || reg == 3))) {                                  /* FSTP1/8/9 */
        out[0] = 0xdd; out[1] = static_cast<uint8_t>(0xd8 + i); return true;
    }
    return false;
}

struct Analysis {
    std::map<uint32_t, SeedKind> funcs;
    std::map<uint32_t, std::vector<uint32_t>> jump_tables;
    size_t insn_count = 0;
};

/* A function routed to port code (src/overrides.cpp): every direct call, export,
 * import and dispatch entry of `va` reaches ovr_<sym>; the lifted body stays
 * callable as orig_<sym>. */
struct GuestOverride {
    uint32_t va = 0;
    std::string sym;    // <image>_<target>, e.g. trespass_004012a0, msvcrt_malloc
    std::string where;  // overrides.txt:line, for messages
};

struct LiftOptions {
    bool annotate = false;
    bool x87_track = true;
    size_t chunk_lines = 60000;
    std::map<uint32_t, GuestOverride> overrides; // by guest VA (load address)
};

struct LiftReport {
    size_t functions = 0;
    size_t chunks = 0;
    size_t dropped_data_seeds = 0;
    size_t failed = 0;
    size_t x87_tracked = 0;
    size_t x87_fallback = 0;
    std::map<std::string, size_t> x87_fallback_by_reason;
    std::map<std::string, size_t> traps_by_reason;
};

// Format loaders
bool load_elf32(const std::string &path, Image &out, std::string &err);
bool load_pe32(const std::string &path, Image &out, std::string &err, uint32_t rebase_to = 0);
bool load_image(const std::string &path, Image &out, std::string &err, uint32_t rebase_to = 0);

// Recursive-descent analyzer (src/analyze.cpp)
Analysis analyze_image(const Image &img);

// Scalar-local x86-32 -> C11 emitter (src/lift.cpp)
LiftReport lift_image(const Image &img, const Analysis &ana,
                      const std::string &out_dir, const LiftOptions &opts);
LiftReport lift_images(std::vector<Image> &imgs, const std::string &out_dir,
                       const LiftOptions &opts);

} // namespace fl
