/* ntdll/slist.c: interlocked singly linked lists (RtlInterlockedPushEntrySList,
 * RtlInterlockedFlushSList). i386 SLIST_HEADER: { SLIST_ENTRY *Next; WORD Depth;
 * WORD Sequence; }; an entry's first ULONG is its Next. One lock serialises every
 * list, which is all the atomicity these need here. */
#include "ntdll.h"
#include <pthread.h>

static pthread_mutex_t g_slist = PTHREAD_MUTEX_INITIALIZER;
static int valid(Ctx *c, uint32_t p, uint32_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }

/* PSLIST_ENTRY RtlInterlockedPushEntrySList(PSLIST_HEADER, PSLIST_ENTRY): the previous first entry. */
static uint32_t api_RtlInterlockedPushEntrySList(Ctx *c) {
    uint32_t head = ARG(0), entry = ARG(1);
    if (!valid(c, head, 8) || !valid(c, entry, 4)) return 0;
    pthread_mutex_lock(&g_slist);
    uint32_t first = ld(c, head, 4);
    st(c, entry, first, 4);
    st(c, head, entry, 4);
    st(c, head + 4, (ld(c, head + 4, 2) + 1) & 0xffff, 2);
    st(c, head + 6, (ld(c, head + 6, 2) + 1) & 0xffff, 2);
    pthread_mutex_unlock(&g_slist);
    return first;
}

/* PSLIST_ENTRY RtlInterlockedFlushSList(PSLIST_HEADER): the whole chain, leaving the list empty. */
static uint32_t api_RtlInterlockedFlushSList(Ctx *c) {
    uint32_t head = ARG(0);
    if (!valid(c, head, 8)) return 0;
    pthread_mutex_lock(&g_slist);
    uint32_t first = ld(c, head, 4);
    st(c, head, 0, 4);
    st(c, head + 4, 0, 2);
    pthread_mutex_unlock(&g_slist);
    return first;
}

const ApiDef ntdll_slist_apis[] = {
    {"ntdll.dll", "RtlInterlockedPushEntrySList", 2, api_RtlInterlockedPushEntrySList},
    {"ntdll.dll", "RtlInterlockedFlushSList", 1, api_RtlInterlockedFlushSList},
};
const size_t ntdll_slist_api_count = sizeof(ntdll_slist_apis) / sizeof(ntdll_slist_apis[0]);
