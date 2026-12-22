/* PE header lookup in an already mapped guest image. */
#include "ntdll.h"

static int range(Ctx *c, uint32_t p, uint32_t size) {
    return p >= LOW && p <= c->memsz && size <= c->memsz - p;
}
static uint32_t api_RtlImageNtHeader(Ctx *c) {
    uint32_t base = ARG(0);
    if (!range(c, base, 64) || ld(c, base, 2) != 0x5a4d) return 0;
    uint32_t offset = ld(c, base + 0x3c, 4);
    if (offset > c->memsz - base) return 0;
    uint32_t nt = base + offset;
    if (!range(c, nt, 24) || ld(c, nt, 4) != 0x4550) return 0;
    uint32_t optional_size = ld(c, nt + 20, 2);
    if (!range(c, nt, 24 + optional_size)) return 0;
    return nt;
}
static uint32_t api_RtlImageDirectoryEntryToData(Ctx *c) {
    uint32_t base = ARG(0);
    uint32_t mapped = ARG(1);
    uint32_t entry = ARG(2) & 0xffffu;
    uint32_t size_out = ARG(3);
    (void)mapped;
    uint32_t nt = api_RtlImageNtHeader(c);
    if (!nt) return 0;
    uint32_t opt_size = ld(c, nt + 20, 2);
    /* PE32 optional header data directories start at offset 96. */
    if (opt_size < 96) return 0;
    uint32_t opt = nt + 24;
    uint32_t dir_rva = 0, dir_size = 0;
    if (entry < 16) {
        uint32_t off = opt + 96u + entry * 8u;
        if (range(c, off, 8)) {
            dir_rva = ld(c, off, 4);
            dir_size = ld(c, off + 4, 4);
        }
    }
    if (size_out && range(c, size_out, 4)) st(c, size_out, dir_rva ? dir_size : 0, 4);
    if (!dir_rva || dir_rva > c->memsz - base) return 0;
    uint32_t p = base + dir_rva;
    if (!range(c, p, 1)) return 0;
    return p;
}
const ApiDef ntdll_image_apis[] = {
    {"ntdll.dll", "RtlImageNtHeader", 1, api_RtlImageNtHeader},
    {"ntdll.dll", "RtlImageDirectoryEntryToData", 4, api_RtlImageDirectoryEntryToData},
};
const size_t ntdll_image_api_count = sizeof ntdll_image_apis / sizeof ntdll_image_apis[0];
