/* Shared DirectDraw state formerly held by Win32Host. */
#include "present.hpp"
#include "host.h"
#include "decls.hpp"
namespace DDraw {
uint32_t s_ddrawWidth = 0, s_ddrawHeight = 0, s_ddrawHwnd = 0;
RenderBackend s_ddrawBackend = RenderBackend::None;
uint32_t& CooperativeWindow() { return s_ddrawHwnd; }
int Host::MyDD_QueryInterface(void* self, void* iid, void** out) { return DDraw::MyDD_QueryInterface(self, iid, out); }
int Host::MyDDS_QueryInterface(void* self, void* iid, void** out) { return DDraw::MyDDS_QueryInterface(self, iid, out); }
uint32_t Host::MyDD_AddRef(void* self) { return DDraw::MyDD_AddRef(self); }
uint32_t Host::MyDD_Release(void* self) { return DDraw::MyDD_Release(self); }
}

#include "ddraw_internal.h"
#include "surface_main.h"
#include "d3d_internal.h"
#include "helhal.h"
namespace DDraw {
/* DirectDraw initialization block. Run on the guest thread
 * inside a guest Scope: the subsystems keep that thread's engine. */
void Startup(uint32_t width, uint32_t height) {
    InitDispatch();
    Guest *engine = Host::GetEngine();
    DDrawInternal::Initialize(engine);
    DDrawSurfaceInternal::Initialize(engine);
    D3DInternal::Initialize(engine);
    s_ddrawWidth = width;
    s_ddrawHeight = height;
}
}
