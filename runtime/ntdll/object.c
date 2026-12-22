/* The virtual DOS drive namespace used by lifted kernelbase drive discovery. */
#include "ntdll.h"
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define DOS_DIRECTORY 0x00dd0001u
static int range(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
int ntdll_has_cdrom(void) {
    if (cd_image_mounted()) return 1;
    const char *root = win32_cd_root();
    struct stat sb;
    return root && *root && !stat(root, &sb) && S_ISDIR(sb.st_mode);
}
static uint32_t api_NtOpenDirectoryObject(Ctx *c) {
    uint32_t out = ARG(0), oa = ARG(2);
    if (!range(c, out, 4) || !range(c, oa, 24)) return STATUS_INVALID_PARAMETER;
    uint32_t name = ld(c, oa + 8, 4);
    if (!range(c, name, 8)) return STATUS_INVALID_PARAMETER;
    uint32_t p = ld(c, name + 4, 4), n = ld(c, name, 2);
    if (!range(c, p, n)) return STATUS_INVALID_PARAMETER;
    const char *expected = "\\DosDevices";
    if (n != strlen(expected) * 2) return STATUS_OBJECT_NAME_NOT_FOUND;
    for (unsigned i = 0; i < n / 2; ++i)
        if (ld(c, p + i * 2, 2) != (unsigned char)expected[i]) return STATUS_OBJECT_NAME_NOT_FOUND;
    st(c, out, DOS_DIRECTORY, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_NtQueryDirectoryObject(Ctx *c) {
    uint32_t buffer = ARG(1), cap = ARG(2), context = ARG(5), length = ARG(6);
    if (ARG(0) != DOS_DIRECTORY || !range(c, context, 4)) return STATUS_INVALID_PARAMETER;
    if (!ARG(3)) return STATUS_NOT_IMPLEMENTED; /* multiple-entry calls need packing */
    uint32_t index = ARG(4) ? 0 : ld(c, context, 4);
    if (index >= (ntdll_has_cdrom() ? 2u : 1u)) return 0x8000001au; /* STATUS_NO_MORE_ENTRIES */
    const char *type = "SymbolicLink";
    uint32_t type_bytes = (uint32_t)strlen(type) * 2;
    uint32_t needed = 16 + 6 + type_bytes + 2;
    if (range(c, length, 4)) st(c, length, needed, 4);
    if (cap < needed) return 0xc0000023u; /* STATUS_BUFFER_TOO_SMALL */
    if (!range(c, buffer, needed)) return STATUS_INVALID_PARAMETER;
    memset(c->mem + buffer, 0, needed);
    st(c, buffer, 4, 2); st(c, buffer + 2, 6, 2); st(c, buffer + 4, buffer + 16, 4);
    st(c, buffer + 8, type_bytes, 2); st(c, buffer + 10, type_bytes + 2, 2);
    st(c, buffer + 12, buffer + 22, 4);
    st(c, buffer + 16, index ? 'D' : 'C', 2); st(c, buffer + 18, ':', 2);
    for (unsigned i = 0; i < type_bytes / 2; ++i) st(c, buffer + 22 + i * 2, type[i], 2);
    st(c, context, index + 1, 4);
    return STATUS_SUCCESS;
}
const ApiDef ntdll_object_apis[] = {
    {"ntdll.dll", "NtOpenDirectoryObject", 3, api_NtOpenDirectoryObject},
    {"ntdll.dll", "NtQueryDirectoryObject", 7, api_NtQueryDirectoryObject},
};
const size_t ntdll_object_api_count = sizeof ntdll_object_apis / sizeof ntdll_object_apis[0];
