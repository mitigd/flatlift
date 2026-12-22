#include "win32/api.hpp"
#include "win32/d3d/DxvkHost.h"
#include "win32/d3d/GuestCom.h"
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <thread>
#include <sys/mman.h>

namespace User32 {
extern bool s_externalVulkanActive;
bool RawInputMouseExclusive();
}

static uint32_t no_display_modes(void*, uint32_t, uint32_t) { return 0; }
static uint32_t no_display_mode(void*, uint32_t, uint32_t, uint32_t, void*) {
    return DxvkBridge::kD3DERR_INVALIDCALL;
}

static uint32_t nested;
static void lifted_callback(Ctx *c) {
    const uint32_t value = ld(c, c->r[ESP] + 4, 4);
    c->r[ECX] = 0xfeed;
    c->cf = c->of = 1;
    c->r[ESP] -= 8;
    st(c, c->r[ESP], 0x500004, 4);
    st(c, c->r[ESP] + 4, value, 4);
    rn_host_call(c, nested);
    assert(!c->halt);
    c->r[EAX] += 10;
    c->ret = ld(c, c->r[ESP], 4);
    c->r[ESP] += 8;
}

extern "C" {
extern const uint32_t rn_image_entry = 0;
extern const uint32_t rn_image_count = 3;
extern const RnImage rn_images[] = {
    {"test.exe", "/games/test.exe", 0x400000, 0x1000, 0, 0},
    {"kernel32.dll", "/wine/kernel32.dll", 0x500000, 0x1000, 0, 1},
    {"kernelbase.dll", "/wine/kernelbase.dll", 0x600000, 0x1000, 0, 1},
};
extern const uint32_t rn_init_count = 0;
extern const uint32_t rn_init_order[1] = {};
extern const uint32_t rn_import_count = 0;
extern const RnImport rn_imports[1] = {};
extern const uint32_t rn_fn_count = 2;
extern const uint32_t rn_fn_addr[] = {0x500800, 0x600800};
extern void (*const rn_fn_ptr[])(Ctx *) = {lifted_callback, lifted_callback};
}

static uint32_t twice(uint32_t value) { return value * 2; }
static unsigned polls;
static uint32_t poll_callback(void *address, float value) {
    assert(address == (void*)0x500800 && value == 7.0f);
    if (++polls < 3) {
        guest::defer_return();
        return 0;
    }
    const Ctx saved = *guest::ctx();
    const uint32_t result = guest::call((uint32_t)(uintptr_t)address, {7});
    assert(!memcmp(&saved, guest::ctx(), sizeof saved));
    return result;
}

static uint32_t typed(Ctx *c, void *opaque) {
    return static_cast<ApiDef *>(opaque)->fn(c);
}

static void export_directory(uint32_t base) {
    guest::wr32(base + 0x3c, 0x80);
    guest::wr32(base + 0x80 + 0x78, 0x200);
    guest::wr32(base + 0x80 + 0x7c, 0x100);
    guest::wr32(base + 0x200 + 16, 17); // ordinal base
    guest::wr32(base + 0x200 + 20, 1);
    guest::wr32(base + 0x200 + 24, 1);
    guest::wr32(base + 0x200 + 28, 0x300);
    guest::wr32(base + 0x200 + 32, 0x304);
    guest::wr32(base + 0x200 + 36, 0x308);
    guest::wr32(base + 0x300, 0x800);
    guest::wr32(base + 0x304, 0x310);
    guest::wr16(base + 0x308, 0);
    guest::write(base + 0x310, "TestExport", 11);
}

int main() {
    Ctx c = {};
    c.memsz = 0x20000000;
    c.mem = static_cast<uint8_t *>(mmap(nullptr, c.memsz, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    assert(c.mem != MAP_FAILED);
    c.fs = 0x10000;
    c.r[ESP] = 0x200000;
    st(&c, c.fs + 0x24, 1, 4);
    g_image_base = 0x400000;

    // Even a native panel with no legacy physical modes must expose usable
    // guest modes through the actual factory vtable (count and enum agree).
    {
        using namespace DxvkBridge;
        void* vt[17] = {};
        vt[6] = (void*)&no_display_modes;
        vt[7] = (void*)&no_display_mode;
        void** factory = vt;
        SetCurrentCtx(&c);
        uint32_t obj = Wrap(&factory, Iface::D3D9);
        assert(obj);
        auto mode_call = [&](unsigned slot, std::initializer_list<uint32_t> args) {
            Ctx invoke = c;
            st(&invoke, invoke.r[ESP], 0x400123, 4);
            st(&invoke, invoke.r[ESP] + 4, obj, 4);
            uint32_t offset = 8;
            for (uint32_t arg : args) { st(&invoke, invoke.r[ESP] + offset, arg, 4); offset += 4; }
            rn_host_call(&invoke, ld(&c, ld(&c, obj, 4) + slot * 4, 4));
            assert(!invoke.halt);
            return invoke.r[EAX];
        };
        uint32_t count = mode_call(6, {0, 22});
        assert(count > 0);
        bool found = false;
        for (uint32_t i = 0; i < count; ++i) {
            assert(mode_call(7, {0, 22, i, 0x220000}) == 0);
            if (ld(&c, 0x220000, 4) == 640 && ld(&c, 0x220004, 4) == 480 &&
                ld(&c, 0x220008, 4) == 60) found = true;
        }
        assert(found && mode_call(7, {0, 22, count, 0x220000}) == kD3DERR_INVALIDCALL);
        assert(mode_call(6, {1, 22}) == 0);
        SetCurrentCtx(nullptr);
    }

    // DXVK keeps the window while any pending or live device owns it.
    assert(!User32::s_externalVulkanActive);
    DxvkHost::BeginDevice(0, 0);
    DxvkHost::BeginDevice(0, 0);
    DxvkHost::AbortDevice();
    assert(User32::s_externalVulkanActive);
    DxvkHost::DeviceCreated(&c);
    DxvkHost::OnDeviceDestroyed(&c);
    assert(!User32::s_externalVulkanActive);
    DxvkHost::BeginDevice(0, 0);
    DxvkHost::AbortDevice();
    assert(!User32::s_externalVulkanActive);

    // C math calls return doubles on x87 and leave cdecl arguments for the caller.
    auto math_call = [&](const char *name, double a, double b, double expected) {
        Ctx math = c;
        finit(&math);
        fpush(&math, 123.0);
        math.r[ESP] = 0x210000;
        st(&math, math.r[ESP], 0x400123, 4);
        std_(&math, math.r[ESP] + 4, a);
        std_(&math, math.r[ESP] + 12, b);
        const uint32_t target = win32_host_addr_of("msvcrt.dll", name);
        assert(target >= HOST_BASE);
        rn_host_call(&math, target);
        assert(!math.halt && math.ret == 0x400123 && math.r[ESP] == 0x210004);
        assert(fabs(*fr(&math, 0) - expected) < 1e-12 && *fr(&math, 1) == 123.0);
        assert(ldd(&math, 0x210004) == a && ldd(&math, 0x21000c) == b);
    };
    math_call("log10", 1000.0, 0, 3.0);
    math_call("log10", 0.1, 0, -1.0);
    math_call("log", 1.0, 0, 0.0);
    math_call("acos", 1.0, 0, 0.0);
    math_call("pow", 2.0, 10.0, 1024.0);
    {
        Ctx bad = c;
        bad.r[ESP] = bad.memsz - 8;
        st(&bad, bad.r[ESP], 0x400123, 4);
        rn_host_call(&bad, win32_host_addr_of("msvcrt.dll", "log10"));
        assert(bad.halt && bad.r[ESP] == bad.memsz - 8 && !bad.ftag);
    }

    // CPU dispatch must select the implemented x87/MMX path, without SSE/FXSR.
    uint32_t cpu_a = 1, cpu_b = 0, cpu_c = 0, cpu_d = 0;
    rn_cpuid(&c, &cpu_a, &cpu_b, &cpu_c, &cpu_d);
    assert(cpu_d & (1u << 4));  // TSC
    assert(cpu_d & (1u << 23)); // MMX
    assert(!(cpu_d & ((1u << 24) | (1u << 25) | (1u << 26)))); // FXSR, SSE, SSE2

    // The Win32 TSC advances at 1 GHz, allowing games to calibrate CPU speed.
    const auto clock_start = std::chrono::steady_clock::now();
    const uint64_t tsc_start = rn_rdtsc(&c);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const uint64_t tsc_elapsed = rn_rdtsc(&c) - tsc_start;
    const auto clock_elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - clock_start).count();
    assert(tsc_elapsed > 0 && tsc_elapsed > (uint64_t)clock_elapsed / 2 &&
           tsc_elapsed < (uint64_t)clock_elapsed * 2);

    assert(guest::on_other_thread());
    {
        guest::Scope scope(&c);
        assert(!guest::on_other_thread());
        auto user_call = [&](const char* name, std::initializer_list<uint32_t> args) {
            Ctx invoke = c;
            st(&invoke, invoke.r[ESP], 0x400123, 4);
            uint32_t offset = 4;
            for (uint32_t arg : args) { st(&invoke, invoke.r[ESP] + offset, arg, 4); offset += 4; }
            rn_host_call(&invoke, win32_host_addr_of("user32.dll", name));
            assert(!invoke.halt);
            return invoke.r[EAX];
        };
        // DEVMODEW grows once before dmSize/dmFields and again before the
        // display fields; treating every field as shifted by 64 corrupts it.
        memset(c.mem + 0x230000, 0, 224);
        st(&c, 0x230044, 220, 2);
        assert(user_call("EnumDisplaySettingsW", {0, 0, 0x230000}) == 1);
        assert(ld(&c, 0x230044, 2) == 220 && (ld(&c, 0x230048, 4) & 0x400000));
        assert(ld(&c, 0x2300ac, 4) > 0 && ld(&c, 0x2300b8, 4) == 60);

        // Wine announces exclusive acquisition via raw-input registration,
        // without creating a mouse in the legacy native DirectInput registry.
        st(&c, 0x230100, 0x00020001, 4); // generic desktop / mouse
        st(&c, 0x230104, 0x230, 4); st(&c, 0x230108, 0x10003, 4);
        assert(user_call("RegisterRawInputDevices", {0x230100, 1, 12}) == 1);
        assert(User32::RawInputMouseExclusive());
        st(&c, 0x230104, 0x100, 4); // background, nonexclusive
        assert(user_call("RegisterRawInputDevices", {0x230100, 1, 12}) == 1);
        assert(!User32::RawInputMouseExclusive());
        st(&c, 0x230104, 1, 4); st(&c, 0x230108, 0, 4);
        assert(user_call("RegisterRawInputDevices", {0x230100, 1, 12}) == 1);
        guest::set_last_error(87);
        assert(guest::last_error() == 87 && ld(&c, c.fs + 0x34, 4) == 87);
        assert(guest::image_base(0x500001) == 0x500000);
        assert(guest::image_base(0x501000) == 0);
        assert(guest::image_path((void*)0x500000) == "/wine/kernel32.dll");
        assert(guest::image_path(nullptr) == "/games/test.exe");
        assert(guest::image_path((void*)0x500001) == "/games/test.exe");

        ApiDef twiceApi = FL_API("test", twice);
        ApiDef pollApi = FL_API("test", poll_callback);
        nested = win32_bind_host("test", "twice", twiceApi.nargs, typed, &twiceApi);
        const uint32_t target = win32_bind_host("test", "poll", pollApi.nargs, typed, &pollApi);
        st(&c, c.r[ESP], 0x400123, 4);
        st(&c, c.r[ESP] + 4, 0x500800, 4);
        st(&c, c.r[ESP] + 8, 0x40e00000, 4); // float 7
        c.r[ECX] = 42;
        rn_host_call(&c, target);
        assert(!c.halt && polls == 3 && c.r[EAX] == 24);
        assert(c.ret == 0x400123 && c.r[ESP] == 0x20000c);
        assert(c.r[ECX] == 42 && !c.cf && !c.of);
        assert(!guest::consume_deferred_return());

        // A small PE export directory points into the lifted callback table.
        const uint32_t base = 0x500000;
        export_directory(base);
        assert(guest::proc_address(base, "TestExport") == 0x500800);
        assert(!guest::proc_address(base + 1, "TestExport"));
        // A loaded Wine image is authoritative even where the bootstrap also
        // has a handwritten export with the requested name.
        assert(!win32_guest_export(&c, "kernel32.dll", "GetCurrentProcessId"));
        assert(guest::call_export("KERNEL32.DLL", "TestExport", {9}) == 28);

        // Real Wine kernel32 forwards operations such as LocalAlloc and
        // FindResourceW to kernelbase. Follow names and ordinals there.
        export_directory(0x600000);
        guest::wr32(base + 0x300, 0x240);
        const char namedForward[] = "KERNELBASE.TestExport";
        guest::write(base + 0x240, namedForward, sizeof namedForward);
        assert(guest::proc_address(base, "TestExport") == 0x600800);
        assert(guest::call_export("kernel32.dll", "TestExport", {9}) == 28);
        const char ordinalForward[] = "kernelbase.#17";
        guest::write(base + 0x240, ordinalForward, sizeof ordinalForward);
        assert(guest::proc_address(base, "TestExport") == 0x600800);
        assert(!guest::proc_address(0x600000, "#16"));
        guest::wr32(0x600000 + 0x300, 0x240);
        const char cycle[] = "kernel32.TestExport";
        guest::write(0x600000 + 0x240, cycle, sizeof cycle);
        assert(!guest::proc_address(base, "TestExport"));
        const char ntForward[] = "NTDLL.RtlGetCurrentPeb";
        guest::write(base + 0x240, ntForward, sizeof ntForward);
        assert(guest::proc_address(base, "TestExport") ==
               win32_host_addr_of("ntdll.dll", "RtlGetCurrentPeb"));

        // A required, unresolved Wine call stops execution visibly.
        assert(!guest::call_export("kernel32.dll", "MissingExport", {}));
        assert(c.halt && c.why);
        c.halt = 0;
        c.why = nullptr;

        std::atomic<bool> ready = false;
        std::thread wake([&] {
            assert(guest::on_other_thread());
            while (!ready.load()) std::this_thread::yield();
            guest::wake_thread(1);
        });
        ready = true;
        guest::block_current_thread(1000);
        wake.join();

        Ctx second = c;
        second.fs = 0x12000;
        st(&second, second.fs + 0x24, 2, 4);
        std::atomic<unsigned> progress = 0;
        std::atomic<bool> stop = false;
        std::thread guestThread([&] {
            guest::Scope secondScope(&second);
            while (!stop.load()) {
                rn_thread_checkpoint(&second);
                ++progress;
            }
        });
        while (progress.load() < 100) std::this_thread::yield();
        assert(guest::thread_active(2));
        guest::set_thread_suspended(2, true);
        const auto parkedProgress = progress.load();
        for (unsigned i = 0; i < 1000; ++i) std::this_thread::yield();
        assert(progress.load() == parkedProgress);
        stop = true;
        guest::set_thread_suspended(2, false);
        guestThread.join();
        bool exited; uint32_t code;
        assert(guest::thread_status(2, exited, code) && exited && code == 0);
    }
    assert(guest::on_other_thread());
    munmap(c.mem, c.memsz);
    puts("guest boundary: typed arguments, deferred calls, nested callbacks, Wine exports and image lookup passed");
}
