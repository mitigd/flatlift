// Host exports of d3d9.dll backed by the bundled native DXVK library.
#include "compat.hpp"
#include "GuestCom.h"
#include "DxvkExports.h"
using namespace DxvkBridge;

namespace {
template <typename... A>
uint32_t invoke(Ctx* c, uint32_t (*fn)(A...), std::index_sequence<>) {
    (void)c; (void)fn; return 0;
}
struct SavedCtx {
    Ctx* prev;
    explicit SavedCtx(Ctx* c) : prev(CurrentCtx()) { SetCurrentCtx(c); }
    ~SavedCtx() { SetCurrentCtx(prev); }
};
uint32_t api_Direct3DCreate9(Ctx* c) {
    SavedCtx guard(c);
    return GuestDirect3DCreate9(ARG(0));
}
uint32_t api_Direct3DCreate9Ex(Ctx* c) {
    SavedCtx guard(c);
    return GuestDirect3DCreate9Ex(ARG(0), ARG(1));
}
uint32_t api_BeginEvent(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_BeginEvent(ARG(0), ARG(1)); }
uint32_t api_EndEvent(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_EndEvent(); }
uint32_t api_SetMarker(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_SetMarker(ARG(0), ARG(1)); }
uint32_t api_SetRegion(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_SetRegion(ARG(0), ARG(1)); }
uint32_t api_QueryRepeatFrame(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_QueryRepeatFrame(); }
uint32_t api_SetOptions(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_SetOptions(ARG(0)); }
uint32_t api_GetStatus(Ctx* c) { SavedCtx g(c); return GuestD3DPERF_GetStatus(); }
uint32_t api_DisableD3DSpy(Ctx* c) { (void)c; return 0; }
uint32_t api_DebugSetMute(Ctx* c) { SavedCtx g(c); return GuestDebugSetMute(); }
} // namespace

extern "C" const ApiDef d3d9_apis[] = {
    {"d3d9.dll", "Direct3DCreate9", 1, api_Direct3DCreate9},
    {"d3d9.dll", "Direct3DCreate9Ex", 2, api_Direct3DCreate9Ex},
    {"d3d9.dll", "D3DPERF_BeginEvent", 2, api_BeginEvent},
    {"d3d9.dll", "D3DPERF_EndEvent", 0, api_EndEvent},
    {"d3d9.dll", "D3DPERF_SetMarker", 2, api_SetMarker},
    {"d3d9.dll", "D3DPERF_SetRegion", 2, api_SetRegion},
    {"d3d9.dll", "D3DPERF_QueryRepeatFrame", 0, api_QueryRepeatFrame},
    {"d3d9.dll", "D3DPERF_SetOptions", 1, api_SetOptions},
    {"d3d9.dll", "D3DPERF_GetStatus", 0, api_GetStatus},
    {"d3d9.dll", "DisableD3DSpy", 0, api_DisableD3DSpy},
    {"d3d9.dll", "DebugSetMute", 0, api_DebugSetMute},
};
extern "C" const size_t d3d9_api_count = sizeof(d3d9_apis) / sizeof(d3d9_apis[0]);
