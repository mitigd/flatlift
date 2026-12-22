/* Real recursive host mutexes and the PE32 RTL_CRITICAL_SECTION layout. */
#define _GNU_SOURCE
#include "ntdll.h"
#include <pthread.h>
#include <errno.h>
#include <string.h>
#include <time.h>

typedef struct { uint8_t *memory; uint32_t address; pthread_mutex_t mutex; } Critical;
static Critical sections[512];
static pthread_mutex_t registry = PTHREAD_MUTEX_INITIALIZER;

static int range(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
static Critical *find(Ctx *c, uint32_t p, int create) {
    if (!range(c, p, 24)) return NULL;
    pthread_mutex_lock(&registry);
    Critical *slot = NULL;
    for (unsigned i = 0; i < 512; ++i) {
        if (sections[i].memory == c->mem && sections[i].address == p) { slot = &sections[i]; break; }
        if (create && !slot && !sections[i].memory) slot = &sections[i];
    }
    if (slot && !slot->memory) {
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        int error = pthread_mutex_init(&slot->mutex, &attr);
        pthread_mutexattr_destroy(&attr);
        if (error) slot = NULL;
        else { slot->memory = c->mem; slot->address = p; }
    }
    pthread_mutex_unlock(&registry);
    return slot;
}
static uint32_t initialize(Ctx *c, uint32_t p, uint32_t spin, uint32_t flags) {
    if (!range(c, p, 24)) return STATUS_INVALID_PARAMETER;
    Critical *section = find(c, p, 1);
    if (!section) return STATUS_NO_MEMORY;
    uint32_t debug = 0;
    if (!(flags & 0x01000000u) || (flags & 0x10000000u)) {
        debug = win32_guest_alloc(c, 32);
        if (!debug) return STATUS_NO_MEMORY;
        st(c, debug + 4, p, 4);
        st(c, debug + 8, debug + 8, 4); st(c, debug + 12, debug + 8, 4);
    }
    memset(c->mem + p, 0, 24);
    st(c, p, debug, 4); st(c, p + 4, 0xffffffffu, 4); st(c, p + 20, spin, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_Initialize(Ctx *c) { return initialize(c, ARG(0), 0, 0); }
static uint32_t api_InitializeEx(Ctx *c) { return initialize(c, ARG(0), ARG(1), ARG(2)); }
static uint32_t enter(Ctx *c, int try_only) {
    uint32_t p = ARG(0);
    Critical *section = find(c, p, 1);
    if (!section) return try_only ? 0 : STATUS_INVALID_PARAMETER;
    int error = try_only ? pthread_mutex_trylock(&section->mutex) : pthread_mutex_lock(&section->mutex);
    if (error) return try_only ? 0 : STATUS_UNSUCCESSFUL;
    st(c, p + 4, ld(c, p + 4, 4) + 1, 4);
    st(c, p + 8, ld(c, p + 8, 4) + 1, 4);
    uint32_t thread = range(c, c->fs + 0x24, 4) ? ld(c, c->fs + 0x24, 4) : 1;
    st(c, p + 12, thread, 4);
    return try_only ? 1 : STATUS_SUCCESS;
}
static uint32_t api_Enter(Ctx *c) { return enter(c, 0); }
static uint32_t api_TryEnter(Ctx *c) { return enter(c, 1); }
static uint32_t api_Leave(Ctx *c) {
    uint32_t p = ARG(0);
    Critical *section = find(c, p, 0);
    if (!section || !ld(c, p + 8, 4)) return STATUS_INVALID_PARAMETER;
    uint32_t depth = ld(c, p + 8, 4) - 1;
    st(c, p + 8, depth, 4); st(c, p + 4, ld(c, p + 4, 4) - 1, 4);
    if (!depth) st(c, p + 12, 0, 4);
    return pthread_mutex_unlock(&section->mutex) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}
static uint32_t api_Delete(Ctx *c) {
    uint32_t p = ARG(0);
    Critical *section = find(c, p, 0);
    if (!section) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&registry);
    int error = pthread_mutex_destroy(&section->mutex);
    if (!error) { section->memory = NULL; section->address = 0; memset(c->mem + p, 0, 24); }
    pthread_mutex_unlock(&registry);
    return error ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}

typedef struct { uint8_t *memory; uint32_t address; pthread_mutex_t mutex; } SrwLock;
static SrwLock srwlocks[256];
static pthread_mutex_t srw_registry = PTHREAD_MUTEX_INITIALIZER;
static SrwLock *find_srw(Ctx *c, uint32_t p, int create) {
    if (!range(c, p, 4)) return NULL;
    pthread_mutex_lock(&srw_registry);
    SrwLock *slot = NULL;
    for (unsigned i = 0; i < 256; ++i) {
        if (srwlocks[i].memory == c->mem && srwlocks[i].address == p) { slot = &srwlocks[i]; break; }
        if (create && !slot && !srwlocks[i].memory) slot = &srwlocks[i];
    }
    if (slot && !slot->memory) {
        pthread_mutexattr_t attr;
        pthread_mutexattr_init(&attr);
        pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
        if (pthread_mutex_init(&slot->mutex, &attr) == 0) {
            slot->memory = c->mem; slot->address = p;
        } else slot = NULL;
        pthread_mutexattr_destroy(&attr);
    }
    pthread_mutex_unlock(&srw_registry);
    return slot;
}
static uint32_t api_RtlInitializeSRWLock(Ctx *c) {
    if (range(c, ARG(0), 4)) st(c, ARG(0), 0u, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlAcquireSRWLock(Ctx *c) {
    SrwLock *l = find_srw(c, ARG(0), 1);
    if (!l) return STATUS_INVALID_PARAMETER;
    return pthread_mutex_lock(&l->mutex) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}
static uint32_t api_RtlReleaseSRWLock(Ctx *c) {
    SrwLock *l = find_srw(c, ARG(0), 0);
    if (!l) return STATUS_INVALID_PARAMETER;
    return pthread_mutex_unlock(&l->mutex) ? STATUS_UNSUCCESSFUL : STATUS_SUCCESS;
}
static uint32_t api_RtlTryAcquireSRWLock(Ctx *c) {
    SrwLock *l = find_srw(c, ARG(0), 1);
    if (!l) return 0;
    return pthread_mutex_trylock(&l->mutex) == 0 ? 1u : 0u;
}
static pthread_mutex_t cv_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv_cond = PTHREAD_COND_INITIALIZER;

static int cv_deadline(Ctx *c, uint32_t p, struct timespec *out) {
    if (!p) return 0;
    if (!range(c, p, 8)) return -1;
    int64_t ticks; memcpy(&ticks, c->mem + p, 8);
    uint64_t ns;
    if (ticks < 0) {
        uint64_t span = (uint64_t)(-(ticks + 1)) + 1;
        ns = span > UINT64_MAX / 100 ? UINT64_MAX : span * 100;
    } else {
        struct timespec now; clock_gettime(CLOCK_REALTIME, &now);
        uint64_t current = (uint64_t)now.tv_sec * 10000000ull + (uint64_t)now.tv_nsec / 100ull + 116444736000000000ull;
        uint64_t span = (uint64_t)ticks > current ? (uint64_t)ticks - current : 0;
        ns = span > UINT64_MAX / 100 ? UINT64_MAX : span * 100;
    }
    struct timespec mono; clock_gettime(CLOCK_MONOTONIC, &mono);
    uint64_t start = (uint64_t)mono.tv_sec * 1000000000ull + mono.tv_nsec;
    uint64_t end = ns > UINT64_MAX - start ? UINT64_MAX : start + ns;
    out->tv_sec = (time_t)(end / 1000000000ull); out->tv_nsec = end % 1000000000ull;
    return 1;
}

static uint32_t cv_sleep_common(Ctx *c, uint32_t var, uint32_t timeout, uint32_t *value_out) {
    struct timespec until; int timed = cv_deadline(c, timeout, &until);
    if (timed < 0) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&cv_mutex);
    uint32_t value = ld(c, var, 4);
    if (value_out) *value_out = value;
    while (ld(c, var, 4) == value) {
        int err = timed ? pthread_cond_timedwait(&cv_cond, &cv_mutex, &until)
                        : pthread_cond_wait(&cv_cond, &cv_mutex);
        if (err == ETIMEDOUT) { pthread_mutex_unlock(&cv_mutex); return 0x102u; }
        if (err) { pthread_mutex_unlock(&cv_mutex); return STATUS_UNSUCCESSFUL; }
    }
    pthread_mutex_unlock(&cv_mutex);
    return STATUS_SUCCESS;
}

static uint32_t api_RtlSleepConditionVariableCS(Ctx *c) {
    uint32_t var = ARG(0), crit = ARG(1), timeout = ARG(2), value = 0;
    if (!range(c, var, 4)) return STATUS_INVALID_PARAMETER;
    struct timespec until; int timed = cv_deadline(c, timeout, &until);
    if (timed < 0) return STATUS_INVALID_PARAMETER;
    /* release critical section while protected from missed wake */
    pthread_mutex_lock(&cv_mutex);
    value = ld(c, var, 4);
    Critical *section = find(c, crit, 0);
    if (!section) { pthread_mutex_unlock(&cv_mutex); return STATUS_INVALID_PARAMETER; }
    uint32_t depth = ld(c, crit + 8, 4);
    /* fully leave CS (recursion depth is expected 1) */
    while (depth) {
        uint32_t d = ld(c, crit + 8, 4);
        st(c, crit + 8, d - 1, 4);
        st(c, crit + 4, ld(c, crit + 4, 4) - 1, 4);
        if (d == 1) st(c, crit + 12, 0, 4);
        pthread_mutex_unlock(&section->mutex);
        depth--;
    }
    uint32_t status = STATUS_SUCCESS;
    while (ld(c, var, 4) == value) {
        int err = timed ? pthread_cond_timedwait(&cv_cond, &cv_mutex, &until)
                        : pthread_cond_wait(&cv_cond, &cv_mutex);
        if (err == ETIMEDOUT) { status = 0x102u; break; }
        if (err) { status = STATUS_UNSUCCESSFUL; break; }
    }
    pthread_mutex_unlock(&cv_mutex);
    for (uint32_t i = 0; i < (depth ? depth : 1); ++i) {
        pthread_mutex_lock(&section->mutex);
        st(c, crit + 4, ld(c, crit + 4, 4) + 1, 4);
        st(c, crit + 8, ld(c, crit + 8, 4) + 1, 4);
    }
    uint32_t thread = range(c, c->fs + 0x24, 4) ? ld(c, c->fs + 0x24, 4) : 1;
    st(c, crit + 12, thread, 4);
    return status;
}

static uint32_t api_RtlSleepConditionVariableSRW(Ctx *c) {
    uint32_t var = ARG(0), lock = ARG(1), timeout = ARG(2);
    if (!range(c, var, 4)) return STATUS_INVALID_PARAMETER;
    struct timespec until; int timed = cv_deadline(c, timeout, &until);
    if (timed < 0) return STATUS_INVALID_PARAMETER;
    SrwLock *l = find_srw(c, lock, 0);
    if (!l) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&cv_mutex);
    uint32_t value = ld(c, var, 4);
    pthread_mutex_unlock(&l->mutex);
    uint32_t status = STATUS_SUCCESS;
    while (ld(c, var, 4) == value) {
        int err = timed ? pthread_cond_timedwait(&cv_cond, &cv_mutex, &until)
                        : pthread_cond_wait(&cv_cond, &cv_mutex);
        if (err == ETIMEDOUT) { status = 0x102u; break; }
        if (err) { status = STATUS_UNSUCCESSFUL; break; }
    }
    pthread_mutex_unlock(&cv_mutex);
    pthread_mutex_lock(&l->mutex);
    return status;
}

static uint32_t api_RtlWakeConditionVariable(Ctx *c) {
    uint32_t var = ARG(0);
    if (!range(c, var, 4)) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&cv_mutex);
    st(c, var, ld(c, var, 4) + 1, 4);
    pthread_cond_broadcast(&cv_cond);
    pthread_mutex_unlock(&cv_mutex);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlWakeAllConditionVariable(Ctx *c) { return api_RtlWakeConditionVariable(c); }
static uint32_t api_RtlWaitOnAddress(Ctx *c) {
    uint32_t addr = ARG(0), compare = ARG(1), size = ARG(2), timeout = ARG(3);
    if (size != 1 && size != 2 && size != 4 && size != 8) return STATUS_INVALID_PARAMETER;
    if (!range(c, addr, size) || !range(c, compare, size)) return STATUS_INVALID_PARAMETER;
    struct timespec until; int timed = cv_deadline(c, timeout, &until);
    if (timed < 0) return STATUS_INVALID_PARAMETER;
    pthread_mutex_lock(&cv_mutex);
    while (!memcmp(c->mem + addr, c->mem + compare, size)) {
        int err = timed ? pthread_cond_timedwait(&cv_cond, &cv_mutex, &until)
                        : pthread_cond_wait(&cv_cond, &cv_mutex);
        if (err == ETIMEDOUT) { pthread_mutex_unlock(&cv_mutex); return 0x102u; }
        if (err) { pthread_mutex_unlock(&cv_mutex); return STATUS_UNSUCCESSFUL; }
    }
    pthread_mutex_unlock(&cv_mutex);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlWakeAddressSingle(Ctx *c) {
    (void)c; pthread_mutex_lock(&cv_mutex); pthread_cond_broadcast(&cv_cond); pthread_mutex_unlock(&cv_mutex); return STATUS_SUCCESS;
}
static uint32_t api_RtlWakeAddressAll(Ctx *c) { return api_RtlWakeAddressSingle(c); }

static uint32_t api_InitializeAndSpinCount(Ctx *c) {
    return initialize(c, ARG(0), ARG(1), 0);
}

const ApiDef ntdll_critical_apis[] = {
    {"ntdll.dll", "RtlInitializeCriticalSection", 1, api_Initialize},
    {"ntdll.dll", "RtlInitializeCriticalSectionAndSpinCount", 2, api_InitializeAndSpinCount},
    {"ntdll.dll", "RtlInitializeCriticalSectionEx", 3, api_InitializeEx},
    {"ntdll.dll", "RtlEnterCriticalSection", 1, api_Enter},
    {"ntdll.dll", "RtlTryEnterCriticalSection", 1, api_TryEnter},
    {"ntdll.dll", "RtlLeaveCriticalSection", 1, api_Leave},
    {"ntdll.dll", "RtlDeleteCriticalSection", 1, api_Delete},
    {"ntdll.dll", "RtlInitializeSRWLock", 1, api_RtlInitializeSRWLock},
    {"ntdll.dll", "RtlAcquireSRWLockExclusive", 1, api_RtlAcquireSRWLock},
    {"ntdll.dll", "RtlReleaseSRWLockExclusive", 1, api_RtlReleaseSRWLock},
    {"ntdll.dll", "RtlAcquireSRWLockShared", 1, api_RtlAcquireSRWLock},
    {"ntdll.dll", "RtlReleaseSRWLockShared", 1, api_RtlReleaseSRWLock},
    {"ntdll.dll", "RtlTryAcquireSRWLockExclusive", 1, api_RtlTryAcquireSRWLock},
    {"ntdll.dll", "RtlTryAcquireSRWLockShared", 1, api_RtlTryAcquireSRWLock},
    {"ntdll.dll", "RtlSleepConditionVariableCS", 3, api_RtlSleepConditionVariableCS},
    {"ntdll.dll", "RtlSleepConditionVariableSRW", 4, api_RtlSleepConditionVariableSRW},
    {"ntdll.dll", "RtlWakeConditionVariable", 1, api_RtlWakeConditionVariable},
    {"ntdll.dll", "RtlWakeAllConditionVariable", 1, api_RtlWakeAllConditionVariable},
    {"ntdll.dll", "RtlWaitOnAddress", 4, api_RtlWaitOnAddress},
    {"ntdll.dll", "RtlWakeAddressSingle", 1, api_RtlWakeAddressSingle},
    {"ntdll.dll", "RtlWakeAddressAll", 1, api_RtlWakeAddressAll},
};
const size_t ntdll_critical_api_count = sizeof ntdll_critical_apis / sizeof ntdll_critical_apis[0];
