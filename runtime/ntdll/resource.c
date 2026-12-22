/* ntdll/resource.c: PE resources of a mapped image (LdrFindResource_U,
 * LdrFindResourceDirectory_U, LdrAccessResource), as NT and Wine resolve them.
 *
 * LDR_RESOURCE_INFO is { Type, Name, Language }: each an integer id (< 0x10000)
 * or a pointer to a NUL-terminated UTF-16 name. `level` says how many of them to
 * walk (1 type, 2 name, 3 language). */
#include "ntdll.h"

#define STATUS_RESOURCE_DATA_NOT_FOUND 0xC0000089u
#define STATUS_RESOURCE_TYPE_NOT_FOUND 0xC000008Au
#define STATUS_RESOURCE_NAME_NOT_FOUND 0xC000008Bu
#define STATUS_RESOURCE_LANG_NOT_FOUND 0xC0000204u
#define STATUS_INVALID_IMAGE_FORMAT    0xC000007Bu

static int range(Ctx *c, uint32_t p, uint32_t size) {
    return p >= LOW && p <= c->memsz && size <= c->memsz - p;
}

/* The image's resource section: its address and size. 0 when the module is not a
 * mapped PE or has no resources. */
static uint32_t resource_root(Ctx *c, uint32_t base, uint32_t *size, uint32_t *status) {
    *status = STATUS_INVALID_IMAGE_FORMAT;
    if (!range(c, base, 64) || ld(c, base, 2) != 0x5a4d) return 0;
    uint32_t nt = base + ld(c, base + 0x3c, 4);
    if (!range(c, nt, 24 + 96 + 3 * 8) || ld(c, nt, 4) != 0x4550) return 0;
    uint32_t opt = nt + 24, opt_size = ld(c, nt + 20, 2);
    if (opt_size < 96 + 3 * 8 || ld(c, opt + 92, 4) < 3) { *status = STATUS_RESOURCE_DATA_NOT_FOUND; return 0; }
    uint32_t rva = ld(c, opt + 96 + 2 * 8, 4), bytes = ld(c, opt + 96 + 2 * 8 + 4, 4);
    *status = STATUS_RESOURCE_DATA_NOT_FOUND;
    if (!rva || bytes < 16 || !range(c, base + rva, bytes)) return 0;
    *size = bytes;
    return base + rva;
}

/* IMAGE_RESOURCE_DIRECTORY: 16 bytes, then NumberOfNamedEntries named entries and
 * NumberOfIdEntries id entries of 8 bytes { Name, OffsetToData }. */
typedef struct { uint32_t root, size; } Res;

static int dir_ok(Ctx *c, const Res *r, uint32_t dir) {
    if (dir < r->root || dir - r->root > r->size - 16) return 0;
    uint32_t n = ld(c, dir + 12, 2) + ld(c, dir + 14, 2);
    return (uint64_t)(dir - r->root) + 16 + 8ull * n <= r->size;
}

/* Child of entry e: a subdirectory (want_dir) or a data entry. */
static uint32_t child(Ctx *c, const Res *r, uint32_t e, int want_dir) {
    uint32_t off = ld(c, e + 4, 4);
    if (!!(off & 0x80000000u) != want_dir) return 0;
    off &= 0x7fffffffu;
    if (want_dir) return dir_ok(c, r, r->root + off) ? r->root + off : 0;
    return off <= r->size - 16 ? r->root + off : 0;
}

/* Entry of `dir` matching key: an integer id, or (is_str) a guest UTF-16 string. */
static uint32_t find_entry(Ctx *c, const Res *r, uint32_t dir, uint32_t key, int is_str) {
    uint32_t named = ld(c, dir + 12, 2), ids = ld(c, dir + 14, 2);
    uint32_t first = dir + 16;
    if (!is_str) {
        for (uint32_t i = named; i < named + ids; ++i)
            if (ld(c, first + 8 * i, 4) == key) return first + 8 * i;
        return 0;
    }
    uint32_t key_len = 0;
    while (range(c, key + 2 * key_len, 2) && ld(c, key + 2 * key_len, 2)) ++key_len;
    for (uint32_t i = 0; i < named; ++i) {
        uint32_t name = ld(c, first + 8 * i, 4);
        if (!(name & 0x80000000u)) continue;
        uint32_t s = r->root + (name & 0x7fffffffu);
        if (s < r->root || s - r->root > r->size - 2) continue;
        uint32_t len = ld(c, s, 2);
        if (len != key_len || (uint64_t)(s - r->root) + 2 + 2ull * len > r->size) continue;
        uint32_t k = 0;
        while (k < len && ld(c, s + 2 + 2 * k, 2) == ld(c, key + 2 * k, 2)) ++k;
        if (k == len) return first + 8 * i;
    }
    return 0;
}

/* Language level: the language asked for, then the fallbacks Wine's loader uses
 * (its neutral sublanguage, neutral, user/system default, English), then the
 * first language there is. */
static uint32_t find_language(Ctx *c, const Res *r, uint32_t dir, uint32_t lang) {
    const uint32_t tries[] = {lang, lang & 0x3ffu, 0x0000u, 0x0400u, 0x0800u, 0x0409u, 0x0009u};
    for (unsigned i = 0; i < sizeof tries / sizeof tries[0]; ++i) {
        uint32_t e = find_entry(c, r, dir, tries[i], 0);
        if (e) return e;
    }
    uint32_t total = ld(c, dir + 12, 2) + ld(c, dir + 14, 2);
    return total ? dir + 16 : 0;
}

/* Walks `level` steps of info from the root; the last entry found, or a status. */
static uint32_t walk(Ctx *c, uint32_t module, uint32_t info, uint32_t level, Res *r, uint32_t *entry) {
    uint32_t status;
    if (!module) module = g_image_base;
    r->root = resource_root(c, module, &r->size, &status);
    if (!r->root) return status;
    if (!dir_ok(c, r, r->root)) return STATUS_INVALID_IMAGE_FORMAT;
    if (level > 3 || (level && !range(c, info, 4 * level))) return STATUS_INVALID_PARAMETER;
    uint32_t dir = r->root, e = 0;
    static const uint32_t not_found[3] = {STATUS_RESOURCE_TYPE_NOT_FOUND, STATUS_RESOURCE_NAME_NOT_FOUND,
                                          STATUS_RESOURCE_LANG_NOT_FOUND};
    for (uint32_t i = 0; i < level; ++i) {
        if (i) {
            dir = child(c, r, e, 1);
            if (!dir) return STATUS_RESOURCE_DATA_NOT_FOUND;
        }
        uint32_t key = ld(c, info + 4 * i, 4);
        e = i == 2 ? find_language(c, r, dir, key) : find_entry(c, r, dir, key, key >= 0x10000u);
        if (!e) return not_found[i];
    }
    *entry = e;
    return STATUS_SUCCESS;
}

/* NTSTATUS LdrFindResourceDirectory_U(HMODULE, const LDR_RESOURCE_INFO *, ULONG level,
 *                                     const IMAGE_RESOURCE_DIRECTORY **dir) */
static uint32_t api_LdrFindResourceDirectory_U(Ctx *c) {
    uint32_t module = ARG(0), info = ARG(1), level = ARG(2), out = ARG(3);
    if (!range(c, out, 4)) return STATUS_INVALID_PARAMETER;
    Res r;
    uint32_t e = 0, status = walk(c, module, info, level, &r, &e);
    if (status) return status;
    uint32_t dir = level ? child(c, &r, e, 1) : r.root;
    if (!dir) return STATUS_RESOURCE_DATA_NOT_FOUND;
    st(c, out, dir, 4);
    return STATUS_SUCCESS;
}

/* NTSTATUS LdrFindResource_U(HMODULE, const LDR_RESOURCE_INFO *, ULONG level,
 *                            const IMAGE_RESOURCE_DATA_ENTRY **entry) */
static uint32_t api_LdrFindResource_U(Ctx *c) {
    uint32_t module = ARG(0), info = ARG(1), level = ARG(2), out = ARG(3);
    if (!range(c, out, 4)) return STATUS_INVALID_PARAMETER;
    if (level != 3) return STATUS_INVALID_PARAMETER; /* only a full path names one data entry */
    Res r;
    uint32_t e = 0, status = walk(c, module, info, level, &r, &e);
    if (status) return status;
    uint32_t data = child(c, &r, e, 0);
    if (!data) return STATUS_RESOURCE_DATA_NOT_FOUND;
    st(c, out, data, 4);
    return STATUS_SUCCESS;
}

/* NTSTATUS LdrAccessResource(HMODULE, const IMAGE_RESOURCE_DATA_ENTRY *, void **ptr, ULONG *size):
 * the data entry's OffsetToData is an RVA in the module. */
static uint32_t api_LdrAccessResource(Ctx *c) {
    uint32_t module = ARG(0), data = ARG(1), ptr = ARG(2), size = ARG(3);
    if (!module) module = g_image_base;
    uint32_t status, bytes, root = resource_root(c, module, &bytes, &status);
    if (!root) return status;
    if (!range(c, data, 16) || data < root || data - root > bytes - 16) return STATUS_RESOURCE_DATA_NOT_FOUND;
    uint32_t rva = ld(c, data, 4), len = ld(c, data + 4, 4);
    if (!range(c, module + rva, len)) return STATUS_RESOURCE_DATA_NOT_FOUND;
    if (ptr && range(c, ptr, 4)) st(c, ptr, module + rva, 4);
    if (size && range(c, size, 4)) st(c, size, len, 4);
    return STATUS_SUCCESS;
}

const ApiDef ntdll_resource_apis[] = {
    {"ntdll.dll", "LdrFindResourceDirectory_U", 4, api_LdrFindResourceDirectory_U},
    {"ntdll.dll", "LdrFindResource_U", 4, api_LdrFindResource_U},
    {"ntdll.dll", "LdrAccessResource", 4, api_LdrAccessResource},
};
const size_t ntdll_resource_api_count = sizeof ntdll_resource_apis / sizeof ntdll_resource_apis[0];
