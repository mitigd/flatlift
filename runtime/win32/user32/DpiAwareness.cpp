// Flatlift-only: per-thread DPI awareness (USER32 has no thread-level API).
// The guest screen is a single 96-DPI display, so awareness changes no coordinates.
extern "C" {
#include "../win32.h"
}

namespace {
// DPI_AWARENESS_CONTEXT pseudo-handles: UNAWARE (-1) .. UNAWARE_GDISCALED (-5).
bool valid_context(uint32_t v) { return v >= 0xfffffffbu; }
thread_local uint32_t t_context = 0xffffffffu; // DPI_AWARENESS_CONTEXT_UNAWARE

uint32_t api_SetThreadDpiAwarenessContext(Ctx *c) {
    uint32_t want = ARG(0);
    if (!valid_context(want)) {
        st(c, c->fs + 0x34u, 87u, 4); // TEB.LastErrorValue = ERROR_INVALID_PARAMETER
        return 0;
    }
    uint32_t prev = t_context;
    t_context = want;
    return prev;
}

uint32_t api_GetThreadDpiAwarenessContext(Ctx *) { return t_context; }
} // namespace

extern "C" const ApiDef user32_dpi_apis[] = {
    {"user32.dll", "SetThreadDpiAwarenessContext", 1, api_SetThreadDpiAwarenessContext},
    {"user32.dll", "GetThreadDpiAwarenessContext", 0, api_GetThreadDpiAwarenessContext},
};
extern "C" const size_t user32_dpi_api_count = sizeof(user32_dpi_apis) / sizeof(user32_dpi_apis[0]);
