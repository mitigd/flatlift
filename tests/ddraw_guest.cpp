#include "win32/ddraw/host.h"
#include "win32/ddraw/ddraw_interfaces.h"
#include "win32/ddraw/ddraw_errors.h"
#include <cassert>
#include <cstdio>
#include <sys/mman.h>

static uint32_t nested;
static void lifted_callback(Ctx *c) {
    uint32_t input = ld(c, c->r[ESP] + 4, 4);
    c->r[ECX] = 0xfeed;
    c->cf = c->of = 1;
    c->r[ESP] -= 8;
    st(c, c->r[ESP], 0x500004, 4);
    st(c, c->r[ESP] + 4, input, 4);
    rn_host_call(c, nested);
    assert(!c->halt);
    c->r[EAX] += 10;
    c->ret = ld(c, c->r[ESP], 4);
    c->r[ESP] += 8;
}
extern "C" {
extern const uint32_t rn_image_entry = 0;
extern const uint32_t rn_image_count = 0;
extern const RnImage rn_images[1] = {};
extern const uint32_t rn_init_count = 0;
extern const uint32_t rn_init_order[1] = {};
extern const uint32_t rn_import_count = 0;
extern const RnImport rn_imports[1] = {};
extern const uint32_t rn_fn_count = 1;
extern const uint32_t rn_fn_addr[1] = {0x500000};
extern void (*const rn_fn_ptr[1])(Ctx *) = {lifted_callback};
}

static uint32_t call(Ctx *c, uint32_t target, std::initializer_list<uint32_t> args) {
    c->r[ESP] = 0x200000;
    st(c, c->r[ESP], 0x500100, 4);
    unsigned i = 0;
    for (uint32_t arg : args) st(c, c->r[ESP] + 4 + i++ * 4, arg, 4);
    rn_host_call(c, target);
    assert(!c->halt);
    assert(c->ret == 0x500100 && c->r[ESP] == 0x200000 + 4 + args.size() * 4);
    return c->r[EAX];
}
static uint32_t method(DDraw::Guest& g, uint32_t object, unsigned slot) {
    uint32_t address = g.read32(g.read32(object) + slot * 4);
    assert(address >= HOST_BASE);
    return address;
}
static uint32_t twice(uint32_t value) { return value * 2; }
static uint32_t callback(uint32_t address, uint32_t value) {
    Ctx saved = *DDraw::guest().context();
    uint32_t result = DDraw::guest().invoke(address, {value});
    assert(!memcmp(&saved, DDraw::guest().context(), sizeof saved));
    return result;
}

int main() {
    Ctx c = {};
    c.memsz = 0x20000000;
    c.mem = static_cast<uint8_t *>(mmap(nullptr, c.memsz, PROT_READ | PROT_WRITE,
                                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0));
    assert(c.mem != MAP_FAILED);
    guest::Scope context(&c);
    DDraw::Guest g(&c);
    DDraw::GuestScope scope(g);
    nested = DDraw::bind("test", "twice", twice);
    uint32_t cb = DDraw::bind("test", "callback", callback);
    c.r[ECX] = 42;
    assert(call(&c, cb, {0x500000, 7}) == 24);
    assert(c.r[ECX] == 42 && !c.cf && !c.of);

    uint32_t object = g.allocate(4), data = g.allocate(128), out = g.allocate(128);
    DDraw::CreateIDirect3DLight(object);
    g.write32(data, 76); /* D3DLIGHT */
    g.write32(data + 4, 1); /* point light */
    for (unsigned i = 8; i < 76; ++i) g.pointer(data, 76)[i] = (uint8_t)i;
    assert(call(&c, method(g, object, 4), {object, data}) == DD_OK);
    g.write32(out, 76);
    assert(call(&c, method(g, object, 5), {object, out}) == DD_OK);
    assert(!memcmp(g.pointer(data, 76), g.pointer(out, 76), 76));
    assert(call(&c, method(g, object, 1), {object}) == 2);
    assert(call(&c, method(g, object, 2), {object}) == 1);
    assert(call(&c, method(g, object, 2), {object}) == 0);
    std::vector<uint8_t> bytes;
    assert(!DDraw::GetLightData(object, bytes));

    for (int version : {1, 2, 3}) {
        object = g.allocate(4);
        DDraw::CreateIDirect3DMaterial(object, version);
        unsigned set = version == 1 ? 4 : 3;
        g.write32(data, 80); /* D3DMATERIAL */
        float color[4] = {1.0f, 0.5f, 0.0f, 1.0f};
        g.write(data + 4, color, sizeof color);
        assert(call(&c, method(g, object, set), {object, data}) == DD_OK);
        g.write32(out, 80);
        assert(call(&c, method(g, object, set + 1), {object, out}) == DD_OK);
        assert(!memcmp(g.pointer(data, 80), g.pointer(out, 80), 80));
        assert(call(&c, method(g, object, set + 2), {object, 0, out}) == DD_OK);
        assert(g.read32(out) == object);
        uint32_t colorValue = 0;
        assert(DDraw::GetMaterialDiffuseColor(object, colorValue) && colorValue == 0xffff8000);
        assert(call(&c, method(g, object, 2), {object}) == 0);
        assert(!DDraw::GetMaterialData(object, bytes));
    }
    /* Bad guest addresses must halt at the boundary, without popping the call. */
    c.r[ESP] = 0x200000;
    st(&c, c.r[ESP], 0x500100, 4);
    st(&c, c.r[ESP] + 4, object, 4);
    st(&c, c.r[ESP] + 8, c.memsz, 4);
    rn_host_call(&c, method(g, object, 3));
    assert(c.halt && c.r[ESP] == 0x200000);
    munmap(c.mem, c.memsz);
    puts("DirectDraw boundary: guest ABI, nested callbacks, light and material vtables passed");
}
