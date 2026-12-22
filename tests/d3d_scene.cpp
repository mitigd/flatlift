#include "win32/ddraw/host.h"
#include "win32/ddraw/ddraw_internal.h"
#include "win32/ddraw/d3d_internal.h"
#include "win32/ddraw/surface_main.h"
#include "win32/ddraw/vulkan/VulkanBridge.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>

extern "C" {
extern const uint32_t rn_image_entry = 0;
extern const uint32_t rn_image_count = 0;
extern const RnImage rn_images[1] = {};
extern const uint32_t rn_init_count = 0;
extern const uint32_t rn_init_order[1] = {};
extern const uint32_t rn_import_count = 0;
extern const RnImport rn_imports[1] = {};
extern const uint32_t rn_fn_count = 0;
extern const uint32_t rn_fn_addr[1] = {};
extern void (*const rn_fn_ptr[1])(Ctx *) = {};
}

int main() {
    setenv("FL_D3D_DEFER_WB", "1", 1);
    setenv("FL_D3D_RING", "0", 1);
    setenv("FL_D3D_MSAA", "0", 1);
    auto& vk = VulkanBridge::Get();
    if (!vk.InitVulkan()) return 77;

    Ctx c{};
    c.memsz = 0x20000000;
    c.mem = static_cast<uint8_t*>(mmap(nullptr, c.memsz, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    assert(c.mem != MAP_FAILED);
    guest::Scope scope(&c);
    DDraw::Guest g(&c);
    DDraw::GuestScope ddScope(g);
    DDraw::DDrawSurfaceInternal::Initialize(&g);
    DDraw::D3DInternal::Initialize(&g);
    DDraw::s_ddrawWidth = 8;
    DDraw::s_ddrawHeight = 6;

    DDraw::InternalSurface surface;
    surface.width = 8;
    surface.height = 6;
    surface.bpp = 32;
    surface.pitch = surface.width * 4;
    surface.ddsCaps = 0x2000; // DDSCAPS_3DDEVICE
    surface.rBitMask = 0x00ff0000;
    surface.gBitMask = 0x0000ff00;
    surface.bBitMask = 0x000000ff;
    surface.guestBufferAddr = guest::alloc(surface.pitch * surface.height);
    const uint32_t address = guest::alloc(4);
    auto* pixels = reinterpret_cast<uint32_t*>(g.GetPointer(surface.guestBufferAddr));
    std::fill_n(pixels, surface.width * surface.height, 0xffff0000); // old red frame
    DDraw::DDrawSurfaceInternal::RegisterSurface(address, surface);
    uint32_t device = 0;
    using D3D = DDraw::D3DInternal;
    assert(D3D::CreateDevice(0, address, device) == 0);

    // Upload old guest pixels and submit a blue clear, leaving guest memory stale.
    assert(D3D::BeginScene(device) == 0);
    assert(D3D::Clear(device, 0, 0, 1, 0xff0000ff, 1.0f, 0) == 0);
    assert(D3D::EndScene(device) == 0);
    assert(pixels[0] == 0xffff0000);

    // An empty scene must not requeue the previous scene's submitted upload.
    assert(D3D::BeginScene(device) == 0);
    assert(D3D::EndScene(device) == 0);
    const uint32_t rect = guest::alloc(16);
    const int32_t onePixel[] = {0, 0, 1, 1};
    guest::write(rect, onePixel, sizeof onePixel);
    assert(D3D::BeginScene(device) == 0);
    assert(D3D::Clear(device, 1, rect, 1, 0xff00ff00, 1.0f, 0) == 0);
    assert(D3D::EndScene(device) == 0);
    D3D::OnRenderTargetAccess(address);
    assert(pixels[0] == 0xff00ff00);
    for (unsigned i = 1; i < surface.width * surface.height; ++i)
        assert(pixels[i] == 0xff0000ff);

    // Conversely, a new CPU upload recorded in an empty scene must survive its
    // discard and reach the GPU when the next nonempty scene is submitted.
    DDraw::InternalSurfaceDesc desc{};
    assert(DDraw::DDrawSurfaceInternal::Lock(address, desc, 0) == 0);
    pixels[1] = 0xffffff00;
    assert(DDraw::DDrawSurfaceInternal::Unlock(address) == 0);
    assert(D3D::BeginScene(device) == 0);
    assert(D3D::EndScene(device) == 0);
    assert(D3D::BeginScene(device) == 0);
    assert(D3D::Clear(device, 1, rect, 1, 0xffffffff, 1.0f, 0) == 0);
    assert(D3D::EndScene(device) == 0);
    D3D::OnRenderTargetAccess(address);
    assert(pixels[0] == 0xffffffff && pixels[1] == 0xffffff00);
    for (unsigned i = 2; i < surface.width * surface.height; ++i)
        assert(pixels[i] == 0xff0000ff);
    delete D3D::GetDeviceState(device);
    munmap(c.mem, c.memsz);
    puts("D3D: deferred clears survive empty scenes; discarded CPU uploads are retried");
}
