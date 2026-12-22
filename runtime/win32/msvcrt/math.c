/* cdecl CRT math: stack doubles in, x87 ST(0) out. */
#include "../win32.h"

static int arguments(Ctx *c, uint32_t bytes) {
    uint64_t end = (uint64_t)c->r[ESP] + 4 + bytes;
    if (c->r[ESP] >= LOW && end <= c->memsz) return 1;
    c->halt = 1;
    c->halt_at = c->ret;
    c->why = "CRT math argument fault";
    return 0;
}
static uint32_t api_acos(Ctx *c) {
    if (arguments(c, 8)) fpush(c, acos(ldd(c, c->r[ESP] + 4)));
    return 0;
}
static uint32_t api_log(Ctx *c) {
    if (arguments(c, 8)) fpush(c, log(ldd(c, c->r[ESP] + 4)));
    return 0;
}
static uint32_t api_log10(Ctx *c) {
    if (arguments(c, 8)) fpush(c, log10(ldd(c, c->r[ESP] + 4)));
    return 0;
}
static uint32_t api_pow(Ctx *c) {
    if (arguments(c, 16)) fpush(c, pow(ldd(c, c->r[ESP] + 4), ldd(c, c->r[ESP] + 12)));
    return 0;
}
const ApiDef msvcrt_math_apis[] = {
    {"msvcrt.dll", "acos", -1, api_acos},
    {"msvcrt.dll", "log", -1, api_log},
    {"msvcrt.dll", "log10", -1, api_log10},
    {"msvcrt.dll", "pow", -1, api_pow},
};
const size_t msvcrt_math_api_count = sizeof msvcrt_math_apis / sizeof msvcrt_math_apis[0];
