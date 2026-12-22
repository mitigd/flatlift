/* advapi32/reg.c: minimal Win32 registry stubs. */
#include "../win32.h"

static uint32_t api_RegNotFound(Ctx *c) { (void)c; return 2u; /* ERROR_FILE_NOT_FOUND */ }

/* No key can be opened, so only predefined roots are valid handles and they have no subkeys. */
static uint32_t api_RegEnumKeyW(Ctx *c) {
    uint32_t hkey = ARG(0);
    return hkey >= 0x80000000u ? 259u /* ERROR_NO_MORE_ITEMS */ : 6u /* ERROR_INVALID_HANDLE */;
}

/* The registry is empty and read-only: keys cannot be created. */
static uint32_t api_RegCreateKeyW(Ctx *c) {
    uint32_t out = ARG(2);
    if (out) st(c, out, 0, 4);
    return 5u; /* ERROR_ACCESS_DENIED */
}

const ApiDef advapi32_reg_apis[] = {
    {"advapi32.dll", "RegOpenKeyA", 3, api_RegNotFound},
    {"advapi32.dll", "RegOpenKeyW", 3, api_RegNotFound},
    {"advapi32.dll", "RegOpenKeyExA", 5, api_RegNotFound},
    {"advapi32.dll", "RegOpenKeyExW", 5, api_RegNotFound},
    {"advapi32.dll", "RegCloseKey", 1, win32_noop0},
    {"advapi32.dll", "RegEnumKeyW", 4, api_RegEnumKeyW},
    {"advapi32.dll", "RegCreateKeyW", 3, api_RegCreateKeyW},
    {"advapi32.dll", "RegQueryValueExA", 6, api_RegNotFound},
    {"advapi32.dll", "RegQueryValueExW", 6, api_RegNotFound},
};
const size_t advapi32_reg_api_count = sizeof(advapi32_reg_apis) / sizeof(advapi32_reg_apis[0]);
