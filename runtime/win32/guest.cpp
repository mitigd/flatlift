#include "guest.hpp"
extern "C" void cd_poll(Ctx *c); // ntdll/cdrom/drive.cpp
#include <algorithm>
#include <cstdio>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <vector>
#include <atomic>

/* See dispatch.c: nonzero makes dispatch run the checkpoint. */
extern "C" { __attribute__((weak)) unsigned rn_checkpoint_work; }

namespace guest {

static thread_local Ctx *current;
static std::atomic<Ctx *> process_context;
static std::atomic<bool> stop_requested;
static void enter_thread(Ctx *c);
static void leave_thread(Ctx *c);

Ctx *ctx() {
    Ctx *c = current ? current : process_context.load(std::memory_order_acquire);
    if (!c) throw std::logic_error("host DLL call without a guest context");
    return c;
}

Scope::Scope(Ctx *c) : previous_(current) { current = c; enter_thread(c); }
Scope::~Scope() { leave_thread(current); current = previous_; }

static constexpr size_t kMaxStringUnits = 1u << 20;

std::string read_string(const void *p) {
    const uint32_t a = (uint32_t)(uintptr_t)p;
    if (!a) return "";
    if (a < 0x10000) return "atom:" + std::to_string(a);
    std::string out;
    for (uint32_t at = a; out.size() < kMaxStringUnits && valid(at, 1); ++at) {
        const char ch = (char)ctx()->mem[at];
        if (!ch) break;
        out.push_back(ch);
    }
    return out;
}

std::string read_string(const void *p, uint32_t len) {
    const uint8_t *s = ptr(p, len);
    return s ? std::string((const char *)s, len) : std::string();
}

std::wstring read_wstring(const void *p) {
    const uint32_t a = (uint32_t)(uintptr_t)p;
    if (!a) return L"";
    if (a < 0x10000) return L"atom:" + std::to_wstring(a);
    std::wstring out;
    for (uint32_t at = a; out.size() < kMaxStringUnits && valid(at, 2); at += 2) {
        const uint16_t unit = (uint16_t)ld(ctx(), at, 2);
        if (!unit) break;
        out.push_back((wchar_t)unit);
    }
    return out;
}

std::wstring read_wstring(const void *p, uint32_t len) {
    const uint8_t *s = ptr(p, (size_t)len * 2);
    if (!s) return L"";
    std::wstring out(len, L'\0');
    for (uint32_t i = 0; i < len; ++i) out[i] = (wchar_t)(s[2 * i] | (s[2 * i + 1] << 8));
    return out;
}

uint32_t write_wstring(void *p, const std::wstring& value, uint32_t capacity) {
    if (!capacity) return 0;
    const uint32_t count = std::min<uint32_t>((uint32_t)value.size(), capacity - 1);
    uint8_t *out = ptr(p, ((size_t)count + 1) * 2);
    if (!out) return 0;
    for (uint32_t i = 0; i < count; ++i) { out[2 * i] = (uint8_t)value[i]; out[2 * i + 1] = (uint8_t)(value[i] >> 8); }
    out[2 * count] = out[2 * count + 1] = 0;
    return count;
}

std::wstring widen_ansi(const std::string& ansi) {
    static const char16_t kCp1252[32] = {
        0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
        0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
    };
    std::wstring out;
    out.reserve(ansi.size());
    for (unsigned char b : ansi) out.push_back((wchar_t)((b >= 0x80 && b <= 0x9F) ? kCp1252[b - 0x80] : b));
    return out;
}

static constexpr uint32_t TEB_LAST_ERROR = 0x34;
void set_last_error(uint32_t error) { wr32(ctx()->fs + TEB_LAST_ERROR, error); }
uint32_t last_error() { return rd32(ctx()->fs + TEB_LAST_ERROR); }

} // namespace guest

namespace guest {

uint32_t call_export(const char *dll, const char *name, std::initializer_list<uint32_t> args) {
    const uint32_t target = win32_guest_export(ctx(), dll, name);
    if (!target) {
        fprintf(stderr, "flatlift: guest export %s!%s is not loaded\n", dll, name);
        ctx()->halt = 1;
        ctx()->halt_at = return_address();
        ctx()->why = "missing lifted DLL export";
        return 0;
    }
    return call(target, args);
}

} // namespace guest

namespace guest {

std::string host_path(const std::string& guestPath) {
    char out[1024];
    if (!win32_resolve_path(guestPath.c_str(), out, sizeof out)) return {};
    return out;
}

} // namespace guest

namespace guest {

/* TEB.ClientId.UniqueThread: lifted kernel32's GetCurrentThreadId. */
static constexpr uint32_t TEB_THREAD_ID = 0x24;

static thread_local bool deferred;
void defer_return() { deferred = true; }
bool consume_deferred_return() { const bool was = deferred; deferred = false; return was; }

/* Per guest thread wake event: BlockCurrentThread waits on it and
 * WakeGuestThread sets it for the guest engine. */
namespace {
struct Wake {
    std::mutex m;
    std::condition_variable cv;
    bool set = false, suspended = false, parked = false, known = false;
    unsigned scopes = 0;
    uint32_t exitCode = 0;
};
std::mutex s_wakeMutex;
std::map<uint32_t, std::shared_ptr<Wake>> s_wakes;
std::atomic<unsigned> suspended_count;
static void checkpoint_work(int d) { __atomic_add_fetch(&rn_checkpoint_work, (unsigned)d, __ATOMIC_RELEASE); }
std::shared_ptr<Wake> wake_of(uint32_t thread) {
    std::lock_guard<std::mutex> lock(s_wakeMutex);
    auto& w = s_wakes[thread];
    if (!w) w = std::make_shared<Wake>();
    return w;
}
}

static uint32_t id_of(Ctx *c) {
    return c && c->fs >= LOW && c->fs <= c->memsz - 0x28 ? ld(c, c->fs + TEB_THREAD_ID, 4) : 0;
}
static void enter_thread(Ctx *c) {
    const uint32_t id = id_of(c);
    if (!id) return;
    auto w = wake_of(id);
    { std::lock_guard<std::mutex> lock(w->m); ++w->scopes; w->known = true; }
    process_context.store(c, std::memory_order_release);
}
static void leave_thread(Ctx *c) {
    const uint32_t id = id_of(c);
    if (!id) return;
    auto w = wake_of(id);
    { std::lock_guard<std::mutex> lock(w->m); if (w->scopes && !--w->scopes) w->exitCode = c->exited ? c->exit_code : c->halt ? 1 : 0; }
    w->cv.notify_all();
}

bool thread_status(uint32_t id, bool& exited, uint32_t& code) {
    std::shared_ptr<Wake> w;
    { std::lock_guard<std::mutex> lock(s_wakeMutex); auto it = s_wakes.find(id); if (it == s_wakes.end()) return false; w = it->second; }
    std::lock_guard<std::mutex> lock(w->m);
    if (!w->known) return false;
    exited = w->scopes == 0;
    code = w->exitCode;
    return true;
}

void thread_checkpoint(Ctx *c) {
    if (stop_requested.load(std::memory_order_acquire)) {
        c->halt = 1; c->why = "host window closed";
        return;
    }
    cd_poll(c); // a disc swap requested with Ctrl+Shift+D
    if (!suspended_count.load(std::memory_order_acquire)) return;
    const uint32_t id = id_of(c);
    if (!id) return;
    auto w = wake_of(id);
    std::unique_lock<std::mutex> lock(w->m);
    if (!w->suspended) return;
    w->parked = true;
    w->cv.notify_all();
    w->cv.wait(lock, [&] { return !w->suspended || stop_requested.load(std::memory_order_acquire); });
    w->parked = false;
    if (stop_requested.load(std::memory_order_acquire)) { c->halt = 1; c->why = "host window closed"; }
}
/* Called by the host loop; each guest thread halts itself at its next
 * checkpoint. Blocked and suspended threads are woken so they reach one. */
void request_stop() {
    if (!stop_requested.exchange(true, std::memory_order_acq_rel)) checkpoint_work(1);
    std::vector<std::shared_ptr<Wake>> all;
    { std::lock_guard<std::mutex> lock(s_wakeMutex); for (auto& [id, w] : s_wakes) all.push_back(w); }
    for (auto& w : all) {
        { std::lock_guard<std::mutex> lock(w->m); w->set = true; }
        w->cv.notify_all();
    }
}

void set_thread_suspended(uint32_t id, bool suspend) {
    auto w = wake_of(id);
    std::unique_lock<std::mutex> lock(w->m);
    if (!w->known || !w->scopes) throw std::runtime_error("suspend/resume of an inactive guest thread");
    if (w->suspended != suspend) {
        w->suspended = suspend;
        if (suspend) { suspended_count.fetch_add(1, std::memory_order_release); checkpoint_work(1); }
        else { suspended_count.fetch_sub(1, std::memory_order_release); checkpoint_work(-1); }
    }
    w->set = true;
    w->cv.notify_all();
    if (suspend && (on_other_thread() || current_thread_handle() != id) && !w->cv.wait_for(lock, std::chrono::seconds(5), [&] { return w->parked || !w->scopes; })) {
        w->suspended = false;
        suspended_count.fetch_sub(1, std::memory_order_release);
        checkpoint_work(-1);
        w->cv.notify_all();
        throw std::runtime_error("guest thread did not reach a dispatcher suspension point");
    }
}

uint32_t current_thread_handle() { return rd32(ctx()->fs + TEB_THREAD_ID); }

void block_current_thread(uint32_t ms) {
    auto w = wake_of(current_thread_handle());
    std::unique_lock<std::mutex> lock(w->m);
    w->cv.wait_for(lock, std::chrono::milliseconds(ms), [&] { return w->set; });
    w->set = false;
    lock.unlock();
    thread_checkpoint(ctx());
}

void yield_thread() { std::this_thread::yield(); }

void wake_thread(uint32_t threadHandle) {
    auto w = wake_of(threadHandle);
    { std::lock_guard<std::mutex> lock(w->m); w->set = true; }
    w->cv.notify_all();
}

bool on_other_thread() { return current == nullptr; }

/* One guest thread exists until the NT boundary creates more (NtCreateThreadEx). */
bool thread_active(uint32_t threadId) { bool exited; uint32_t code; return thread_status(threadId, exited, code) && !exited; }

uint32_t proc_address(uint32_t imageBase, const char *name) { return win32_image_export(ctx(), imageBase, name); }

namespace {
struct RawStub { void *fn; unsigned nargs; };
uint32_t invoke_raw(Ctx *c, void *opaque) {
    const RawStub *s = static_cast<const RawStub *>(opaque);
    Scope scope(c);
    uintptr_t a[12] = {};
    for (unsigned i = 0; i < s->nargs && i < 12; ++i) a[i] = ARG(i);
    using F = uintptr_t (*)(uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t,
                            uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t, uintptr_t);
    /* 32-bit guest values widen to the host argument registers and stack slots
     * the host function reads them from. */
    return (uint32_t)reinterpret_cast<F>(s->fn)(a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11]);
}
}

uint32_t register_stub(const char *dll, const char *name, void *fn, unsigned nargs, bool cdecl) {
    if (nargs > 12) throw std::logic_error("register_stub: more than 12 arguments");
    static std::mutex m;
    static std::map<std::string, std::unique_ptr<RawStub>> stubs;
    std::lock_guard<std::mutex> lock(m);
    auto& s = stubs[std::string(dll) + "!" + name];
    if (!s) s.reset(new RawStub{fn, nargs});
    return win32_bind_host(dll, name, cdecl ? -1 : (int)nargs, invoke_raw, s.get());
}

extern "C" uint32_t nt_thread_object_create(uint32_t *out_handle);
extern "C" void nt_thread_object_finish(uint32_t handle);

struct GuestThreadStart {
    Ctx *parent;
    uint32_t start, param, teb, stack_top, stack_limit, thread_id, handle;
};

static void guest_thread_body(GuestThreadStart *a) {
    Ctx *t = (Ctx *)calloc(1, sizeof(Ctx));
    if (!t) { nt_thread_object_finish(a->handle); free(a); return; }
    t->mem = a->parent->mem;
    t->memsz = a->parent->memsz;
    t->fs = a->teb;
    finit(t);
    t->fcw = 0x027f;
    st(t, a->teb + 0x04, a->stack_top, 4);
    st(t, a->teb + 0x08, a->stack_limit, 4);
    st(t, a->teb + 0x18, a->teb, 4);
    st(t, a->teb + 0x24, a->thread_id, 4);
    uint32_t sp = a->stack_top;
    sp -= 4; st(t, sp, a->param, 4);
    sp -= 4; st(t, sp, 0, 4);
    t->r[ESP] = sp;
    fprintf(stderr, "[thread] start tid=%u start=0x%08x fs=0x%08x sp=0x%08x\n", a->thread_id, a->start, a->teb, sp);
    {
        guest::Scope scope(t);
        rn_call(t, a->start);
    }
    fprintf(stderr, "[thread] exit tid=%u halt=%d at=0x%08x why=%s exited=%d code=%d\n", a->thread_id, t->halt, t->halt_at, t->why ? t->why : "", t->exited, t->exit_code);
    nt_thread_object_finish(a->handle);
    free(t);
    free(a);
}

extern "C" uint32_t win32_spawn_guest_thread(Ctx *parent, uint32_t start, uint32_t param,
        uint32_t teb, uint32_t stack_top, uint32_t stack_limit, uint32_t thread_id) {
    uint32_t handle = 0;
    if (nt_thread_object_create(&handle) != 0) return 0;
    GuestThreadStart *a = (GuestThreadStart *)calloc(1, sizeof(GuestThreadStart));
    if (!a) { nt_thread_object_finish(handle); return 0; }
    a->parent = parent; a->start = start; a->param = param; a->teb = teb;
    a->stack_top = stack_top; a->stack_limit = stack_limit;
    a->thread_id = thread_id; a->handle = handle;
    try {
        std::thread(guest_thread_body, a).detach();
    } catch (...) {
        nt_thread_object_finish(handle);
        free(a);
        return 0;
    }
    return handle;
}

} // namespace guest

extern "C" void rn_thread_checkpoint(Ctx *c) { guest::thread_checkpoint(c); }
