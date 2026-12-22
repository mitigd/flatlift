/* NT dispatcher objects shared by Wine waits, USER32 and DirectInput. */
#define _GNU_SOURCE
#include "ntdll.h"
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define INVALID_HANDLE 0xc0000008u
#define OBJECT_TYPE_MISMATCH 0xc0000024u
#define OBJECT_NAME_EXISTS 0x40000000u
#define TIMEOUT 0x102u
#define SYNC_BASE 0x51000000u
#define SYNC_SLOTS 1024u

typedef struct {
    uint32_t handle, kind, refs, owner, count, maximum;
    int signaled, manual;
    uint16_t name[260];
} SyncObject;
static SyncObject objects[SYNC_SLOTS];
static uint32_t next_handle = SYNC_BASE;
static pthread_mutex_t sync_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sync_cond;
static pthread_once_t sync_once = PTHREAD_ONCE_INIT;
static void initialize(void) {
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&sync_cond, &attr);
    pthread_condattr_destroy(&attr);
}
static void lock(void) { pthread_once(&sync_once, initialize); pthread_mutex_lock(&sync_mutex); }
static void unlock(void) { pthread_mutex_unlock(&sync_mutex); }
static int valid(Ctx *c, uint32_t p, size_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }
/* Completed I/O APCs belong to the issuing guest thread and run only when it
 * enters an alertable wait. Pop before invoking so callbacks may queue more. */
typedef struct IoApc {
    struct IoApc *next;
    Ctx *owner;
    uint32_t routine, context, iosb;
} IoApc;
static _Thread_local IoApc *io_apcs;
uint32_t nt_queue_io_apc(Ctx *c, uint32_t routine, uint32_t context, uint32_t iosb) {
    IoApc *apc = malloc(sizeof *apc);
    if (!apc) return STATUS_NO_MEMORY;
    *apc = (IoApc){NULL, c, routine, context, iosb};
    IoApc **tail = &io_apcs;
    while (*tail) tail = &(*tail)->next;
    *tail = apc;
    return STATUS_SUCCESS;
}
static int dispatch_io_apcs(Ctx *c) {
    int delivered = 0;
    for (;;) {
        IoApc **link = &io_apcs;
        while (*link && (*link)->owner != c) link = &(*link)->next;
        if (!*link) return delivered;
        IoApc *apc = *link;
        *link = apc->next;
        uint32_t routine = apc->routine, args[] = {apc->context, apc->iosb, 0};
        free(apc);
        win32_invoke_guest(c, routine, args, 3);
        delivered = 1;
        if (c->halt || c->exited || c->jump_target) return delivered;
    }
}
static SyncObject *lookup(uint32_t h);
uint32_t nt_thread_object_create(uint32_t *out_handle) {
    lock();
    SyncObject *o = NULL;
    for (unsigned i = 0; i < SYNC_SLOTS; ++i) if (!objects[i].refs) { o = &objects[i]; break; }
    if (!o) { unlock(); return STATUS_NO_MEMORY; }
    memset(o, 0, sizeof *o);
    o->kind = NT_OBJECT_THREAD;
    o->refs = 1;
    o->handle = next_handle++;
    o->manual = 1;
    o->signaled = 0;
    *out_handle = o->handle;
    unlock();
    return STATUS_SUCCESS;
}
void nt_thread_object_finish(uint32_t handle) {
    lock();
    SyncObject *o = lookup(handle);
    if (o) { o->signaled = 1; pthread_cond_broadcast(&sync_cond); }
    unlock();
}
static uint32_t tid(Ctx *c) { return valid(c, c->fs + 0x24, 4) ? ld(c, c->fs + 0x24, 4) : 1; }
static SyncObject *lookup(uint32_t h) {
    for (unsigned i = 0; i < SYNC_SLOTS; ++i) if (objects[i].handle == h && objects[i].refs) return &objects[i];
    return NULL;
}
static int signaled(const SyncObject *o, uint32_t thread) {
    return o->kind == NT_OBJECT_MUTEX ? (!o->owner || o->owner == thread) :
           o->kind == NT_OBJECT_SEMAPHORE ? o->count != 0 : o->signaled;
}
static void consume(SyncObject *o, uint32_t thread) {
    if (o->kind == NT_OBJECT_MUTEX) { o->owner = thread; ++o->count; }
    else if (o->kind == NT_OBJECT_SEMAPHORE) --o->count;
    else if (!o->manual) o->signaled = 0;
}
int nt_object_kind(uint32_t h) { lock(); SyncObject *o = lookup(h); int kind = o ? (int)o->kind : 0; unlock(); return kind; }
int nt_object_signaled(uint32_t h, uint32_t thread) {
    lock(); SyncObject *o = lookup(h); int yes = o && signaled(o, thread); unlock(); return yes;
}
int nt_object_consume(uint32_t h, uint32_t thread) {
    lock(); SyncObject *o = lookup(h); int yes = o && signaled(o, thread); if (yes) consume(o, thread); unlock(); return yes;
}
int nt_object_signal(uint32_t h) {
    lock(); SyncObject *o = lookup(h); int yes = o && o->kind == NT_OBJECT_EVENT;
    if (yes) { o->signaled = 1; pthread_cond_broadcast(&sync_cond); } unlock(); return yes;
}
int nt_sync_close(uint32_t h) {
    lock(); SyncObject *o = lookup(h); int yes = o != NULL;
    if (o && !--o->refs) { memset(o, 0, sizeof *o); pthread_cond_broadcast(&sync_cond); }
    unlock(); return yes;
}
static uint32_t object_name(Ctx *c, uint32_t oa, uint16_t out[260]) {
    out[0] = 0; if (!oa) return 0;
    if (!valid(c, oa, 24)) return STATUS_INVALID_PARAMETER;
    uint32_t us = ld(c, oa + 8, 4); if (!us) return 0;
    if (!valid(c, us, 8)) return STATUS_INVALID_PARAMETER;
    uint32_t len = ld(c, us, 2), p = ld(c, us + 4, 4);
    if ((len & 1) || len >= 520 || !valid(c, p, len)) return STATUS_INVALID_PARAMETER;
    for (uint32_t i = 0; i < len / 2; ++i) {
        uint16_t ch = (uint16_t)ld(c, p + i * 2, 2);
        if ((ld(c, oa + 12, 4) & 0x40) && ch >= 'A' && ch <= 'Z') ch += 'a' - 'A';
        out[i] = ch;
    }
    out[len / 2] = 0; return 0;
}
static uint32_t create(Ctx *c, uint32_t kind, int open_only) {
    uint32_t out = ARG(0), oa = ARG(2); uint16_t name[260];
    if (!valid(c, out, 4)) return STATUS_INVALID_PARAMETER;
    uint32_t status = object_name(c, oa, name); if (status) return status;
    if (!open_only) {
        if (kind == NT_OBJECT_EVENT && ARG(3) > 1) return STATUS_INVALID_PARAMETER;
        if (kind == NT_OBJECT_SEMAPHORE && ((int32_t)ARG(3) < 0 || (int32_t)ARG(4) <= 0 || ARG(3) > ARG(4))) return STATUS_INVALID_PARAMETER;
    }
    lock(); SyncObject *o = NULL;
    if (name[0]) for (unsigned i = 0; i < SYNC_SLOTS; ++i) {
        if (objects[i].refs) {
            size_t n = 0; while (name[n]) ++n;
            if (!memcmp(objects[i].name, name, (n + 1) * 2)) { o = &objects[i]; break; }
        }
    }
    if (o) {
        if (o->kind != kind) status = OBJECT_TYPE_MISMATCH;
        else { ++o->refs; st(c, out, o->handle, 4); status = open_only ? 0 : OBJECT_NAME_EXISTS; }
    } else if (open_only) status = STATUS_OBJECT_NAME_NOT_FOUND;
    else {
        for (unsigned i = 0; i < SYNC_SLOTS; ++i) if (!objects[i].refs) { o = &objects[i]; break; }
        if (!o) status = STATUS_NO_MEMORY;
        else {
            memset(o, 0, sizeof *o); o->kind = kind; o->refs = 1; o->handle = next_handle++;
            size_t n = 0; while (name[n]) ++n; memcpy(o->name, name, (n + 1) * 2);
            if (kind == NT_OBJECT_EVENT) { o->manual = ARG(3) == 0; o->signaled = ARG(4) != 0; }
            else if (kind == NT_OBJECT_MUTEX && ARG(3)) { o->owner = tid(c); o->count = 1; }
            else if (kind == NT_OBJECT_SEMAPHORE) { o->count = ARG(3); o->maximum = ARG(4); }
            st(c, out, o->handle, 4);
        }
    }
    unlock(); return status;
}
static uint32_t api_NtCreateEvent(Ctx *c) { return create(c, NT_OBJECT_EVENT, 0); }
static uint32_t api_NtOpenEvent(Ctx *c) { return create(c, NT_OBJECT_EVENT, 1); }
static uint32_t api_NtCreateMutant(Ctx *c) { return create(c, NT_OBJECT_MUTEX, 0); }
static uint32_t api_NtOpenMutant(Ctx *c) { return create(c, NT_OBJECT_MUTEX, 1); }
static uint32_t api_NtCreateSemaphore(Ctx *c) { return create(c, NT_OBJECT_SEMAPHORE, 0); }
static uint32_t api_NtOpenSemaphore(Ctx *c) { return create(c, NT_OBJECT_SEMAPHORE, 1); }
static uint32_t event_state(Ctx *c, int state) {
    uint32_t previous = ARG(1); if (previous && !valid(c, previous, 4)) return STATUS_INVALID_PARAMETER;
    lock(); SyncObject *o = lookup(ARG(0)); uint32_t result = !o ? INVALID_HANDLE : o->kind != NT_OBJECT_EVENT ? OBJECT_TYPE_MISMATCH : 0;
    if (getenv("FL_SYNC_TRACE")) { uint32_t tidv = valid(c,c->fs+0x24,4)?ld(c,c->fs+0x24,4):0; fprintf(stderr,"[sync] tid=%u %s handle=%08x kind=%u prev=%d\n",tidv,state?"SetEvent":"ResetEvent",ARG(0),o?o->kind:99,o?o->signaled:0); }
    if (!result) { if (previous) st(c, previous, o->signaled, 4); o->signaled = state; if (state) pthread_cond_broadcast(&sync_cond); }
    unlock(); return result;
}
static uint32_t api_NtSetEvent(Ctx *c) { return event_state(c, 1); }
static uint32_t api_NtResetEvent(Ctx *c) { return event_state(c, 0); }
static uint32_t api_NtClearEvent(Ctx *c) { lock(); SyncObject *o=lookup(ARG(0)); uint32_t result=!o?INVALID_HANDLE:o->kind!=NT_OBJECT_EVENT?OBJECT_TYPE_MISMATCH:0; if (!result) o->signaled=0; unlock(); return result; }
static uint32_t api_NtReleaseMutant(Ctx *c) {
    if (ARG(1) && !valid(c, ARG(1), 4)) return STATUS_INVALID_PARAMETER;
    lock(); SyncObject *o = lookup(ARG(0)); uint32_t result = !o ? INVALID_HANDLE : o->kind != NT_OBJECT_MUTEX ? OBJECT_TYPE_MISMATCH : o->owner != tid(c) ? 0xc0000046u : 0;
    if (!result) { if (ARG(1)) st(c, ARG(1), 1u - o->count, 4); if (!--o->count) { o->owner = 0; pthread_cond_broadcast(&sync_cond); } }
    unlock(); return result;
}
static uint32_t api_NtReleaseSemaphore(Ctx *c) {
    if ((int32_t)ARG(1) <= 0 || (ARG(2) && !valid(c, ARG(2), 4))) return STATUS_INVALID_PARAMETER;
    lock(); SyncObject *o = lookup(ARG(0)); uint32_t result = !o ? INVALID_HANDLE : o->kind != NT_OBJECT_SEMAPHORE ? OBJECT_TYPE_MISMATCH : ARG(1) > o->maximum - o->count ? 0xc0000047u : 0;
    if (!result) { if (ARG(2)) st(c, ARG(2), o->count, 4); o->count += ARG(1); pthread_cond_broadcast(&sync_cond); }
    unlock(); return result;
}
static uint64_t now_ns(clockid_t clock) { struct timespec t; clock_gettime(clock, &t); return (uint64_t)t.tv_sec * 1000000000ull + t.tv_nsec; }
static int deadline(Ctx *c, uint32_t p, struct timespec *out) {
    if (!p) return 0;
    if (!valid(c, p, 8)) return -1;
    int64_t ticks; memcpy(&ticks, c->mem + p, 8);
    uint64_t ns;
    if (ticks < 0) { uint64_t span = (uint64_t)(-(ticks + 1)) + 1; ns = span > UINT64_MAX / 100 ? UINT64_MAX : span * 100; }
    else {
        uint64_t current = now_ns(CLOCK_REALTIME) / 100 + 116444736000000000ull;
        uint64_t span = (uint64_t)ticks > current ? (uint64_t)ticks - current : 0;
        ns = span > UINT64_MAX / 100 ? UINT64_MAX : span * 100;
    }
    uint64_t start = now_ns(CLOCK_MONOTONIC), end = ns > UINT64_MAX - start ? UINT64_MAX : start + ns;
    out->tv_sec = (time_t)(end / 1000000000ull); out->tv_nsec = end % 1000000000ull; return 1;
}
static uint32_t wait_objects(Ctx *c, const uint32_t *handles, uint32_t count, int all, uint32_t timeout) {
    struct timespec until; int timed = deadline(c, timeout, &until); if (timed < 0) return STATUS_INVALID_PARAMETER;
    uint32_t thread = tid(c); lock();
    for (;;) {
        int ready = 1; uint32_t chosen = count;
        for (uint32_t i=0; i<count; ++i) {
            SyncObject *o=lookup(handles[i]); if (!o) { unlock(); return INVALID_HANDLE; }
            if (signaled(o,thread)) { if (chosen == count) chosen=i; } else ready=0;
        }
        if ((all && ready) || (!all && chosen < count)) {
            if (all) for (uint32_t i=0;i<count;++i) consume(lookup(handles[i]),thread);
            else consume(lookup(handles[chosen]),thread);
            unlock(); return all ? 0 : chosen;
        }
        int error = timed ? pthread_cond_timedwait(&sync_cond,&sync_mutex,&until) : pthread_cond_wait(&sync_cond,&sync_mutex);
        if (error == ETIMEDOUT) { if (getenv("FL_SYNC_TRACE")) fprintf(stderr,"[sync] tid=%u wait timeout\n",thread); unlock(); return TIMEOUT; }
        if (error) { unlock(); return STATUS_UNSUCCESSFUL; }
    }
}
static uint32_t api_NtWaitForSingleObject(Ctx *c) {
    uint32_t h = ARG(0);
    if (!nt_object_kind(h)) return INVALID_HANDLE;
    if (ARG(2) && !valid(c, ARG(2), 8)) return STATUS_INVALID_PARAMETER;
    if (ARG(1) && dispatch_io_apcs(c)) return 0xc0u; /* STATUS_USER_APC */
    return wait_objects(c, &h, 1, 0, ARG(2));
}
static uint32_t api_NtWaitForMultipleObjects(Ctx *c) {
    uint32_t n=ARG(0), p=ARG(1), handles[64]; if (!n || n>64 || ARG(2)>1 || !valid(c,p,n*4)) return STATUS_INVALID_PARAMETER;
    for (uint32_t i=0;i<n;++i) { handles[i]=ld(c,p+i*4,4); if (!ARG(2)) for(uint32_t j=0;j<i;++j) if(handles[j]==handles[i]) return STATUS_INVALID_PARAMETER; }
    for (uint32_t i = 0; i < n; ++i) if (!nt_object_kind(handles[i])) return INVALID_HANDLE;
    if (ARG(4) && !valid(c, ARG(4), 8)) return STATUS_INVALID_PARAMETER;
    if (ARG(3) && dispatch_io_apcs(c)) return 0xc0u;
    if (getenv("FL_SYNC_TRACE")) {
        uint32_t tidv = valid(c,c->fs+0x24,4)?ld(c,c->fs+0x24,4):0;
        long long tv=0; if(ARG(4) && valid(c,ARG(4),8)) memcpy(&tv,c->mem+ARG(4),8);
        fprintf(stderr,"[sync] tid=%u WaitMulti n=%u all=%u timeout=%08x val=%lld handles:",tidv,n,ARG(2)==0,ARG(4),tv);
        for(uint32_t i=0;i<n;++i){ SyncObject *o=lookup(handles[i]); fprintf(stderr," %08x(kind=%u,sig=%u)",handles[i],o?o->kind:99,o?o->signaled:0); }
        fprintf(stderr,"\n");
    }
    return wait_objects(c,handles,n,ARG(2)==0,ARG(4));
}
static uint32_t api_NtDelayExecution(Ctx *c) {
    struct timespec until; if (deadline(c,ARG(1),&until)!=1) return STATUS_INVALID_PARAMETER;
    if (ARG(0) && dispatch_io_apcs(c)) return 0xc0u;
    lock(); int error; do { error=pthread_cond_timedwait(&sync_cond,&sync_mutex,&until); } while (!error);
    unlock(); return error==ETIMEDOUT ? 0 : STATUS_UNSUCCESSFUL;
}
static uint32_t api_RtlRunOnceExecuteOnce(Ctx *c) {
    uint32_t once=ARG(0), callback=ARG(1), parameter=ARG(2), context=ARG(3);
    if (!valid(c,once,4) || !callback || (context && !valid(c,context,4))) return STATUS_INVALID_PARAMETER;
    lock(); uint32_t state;
    while ((state=ld(c,once,4))&1) pthread_cond_wait(&sync_cond,&sync_mutex);
    if (state&2) { if(context) st(c,context,state&~3u,4); unlock(); return 0; }
    st(c,once,1,4); unlock();
    uint32_t out=win32_guest_alloc(c,4); if (!out) { lock(); st(c,once,0,4); pthread_cond_broadcast(&sync_cond); unlock(); return STATUS_NO_MEMORY; }
    uint32_t args[]={once,parameter,out}; uint32_t ok=win32_invoke_guest(c,callback,args,3), value=ld(c,out,4);
    lock(); st(c,once,ok && !(value&3) ? value|2u : 0,4); pthread_cond_broadcast(&sync_cond); unlock();
    if (!ok || (value&3)) return STATUS_UNSUCCESSFUL;
    if (context) st(c,context,value,4);
    return 0;
}
#define API(name,n) {"ntdll.dll",#name,n,api_##name}
const ApiDef ntdll_sync_apis[] = {
    API(NtCreateEvent,5), API(NtOpenEvent,3), API(NtSetEvent,2), API(NtResetEvent,2), API(NtClearEvent,1),
    API(NtCreateMutant,4), API(NtOpenMutant,3), API(NtReleaseMutant,2),
    API(NtCreateSemaphore,5), API(NtOpenSemaphore,3), API(NtReleaseSemaphore,3),
    API(NtWaitForSingleObject,3), API(NtWaitForMultipleObjects,5), API(NtDelayExecution,2), API(RtlRunOnceExecuteOnce,4),
};
const size_t ntdll_sync_api_count=sizeof ntdll_sync_apis/sizeof ntdll_sync_apis[0];
