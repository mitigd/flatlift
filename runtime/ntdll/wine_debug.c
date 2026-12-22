/* ntdll/wine_debug.c: Wine's debug channels (__wine_dbg_*), which the lifted Wine
 * DLLs' ERR/FIXME/WARN/TRACE macros call. WINEDEBUG takes Wine's syntax, e.g.
 * WINEDEBUG=+dsound,+mmdevapi or WINEDEBUG=err+all,fixme+all,-heap; unset, every
 * channel is off. Messages go to stderr as "[wine] tid:class:channel:function ...". */
#include "ntdll.h"
#include "../win32/win32.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { FIXME, ERR, WARN, TRACE, INIT = 7 };
#define ALL_CLASSES ((1u << FIXME) | (1u << ERR) | (1u << WARN) | (1u << TRACE))
#define MAX_OPTS 64

typedef struct { char name[16]; unsigned char set, clear; } Option;
static Option g_opts[MAX_OPTS];
static int g_nopts;
static unsigned char g_default_set, g_default_clear;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_strings, g_str_pos; /* guest ring for __wine_dbg_strdup */
#define STRINGS_SIZE 8192u

static int valid(Ctx *c, uint32_t p, uint32_t n) { return p >= LOW && p <= c->memsz && n <= c->memsz - p; }

/* "[class][+|-]channel" items separated by ',' or ';'. */
static void init_options(void) {
    const char *env = getenv("WINEDEBUG");
    if (!env) return;
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", env);
    for (char *item = strtok(buf, ",;"); item; item = strtok(NULL, ",;")) {
        char *op = strpbrk(item, "+-");
        if (!op) continue;
        unsigned char mask = ALL_CLASSES;
        if (op != item) {
            char cls[8] = {0};
            size_t n = (size_t)(op - item) < sizeof cls - 1 ? (size_t)(op - item) : sizeof cls - 1;
            memcpy(cls, item, n);
            if (!strcmp(cls, "fixme")) mask = 1u << FIXME;
            else if (!strcmp(cls, "err")) mask = 1u << ERR;
            else if (!strcmp(cls, "warn")) mask = 1u << WARN;
            else if (!strcmp(cls, "trace")) mask = 1u << TRACE;
            else continue;
        }
        const char *ch = op + 1;
        int on = *op == '+';
        if (!strcmp(ch, "all")) {
            if (on) { g_default_set |= mask; g_default_clear &= (unsigned char)~mask; }
            else { g_default_clear |= mask; g_default_set &= (unsigned char)~mask; }
            continue;
        }
        Option *o = NULL;
        for (int i = 0; i < g_nopts; ++i) if (!strcmp(g_opts[i].name, ch)) o = &g_opts[i];
        if (!o && g_nopts < MAX_OPTS) {
            o = &g_opts[g_nopts++];
            snprintf(o->name, sizeof o->name, "%s", ch);
        }
        if (!o) continue;
        if (on) { o->set |= mask; o->clear &= (unsigned char)~mask; }
        else { o->clear |= mask; o->set &= (unsigned char)~mask; }
    }
}

static unsigned char flags_for(const char *name) {
    pthread_once(&g_once, init_options);
    unsigned char f = g_default_set & (unsigned char)~g_default_clear;
    for (int i = 0; i < g_nopts; ++i)
        if (!strcmp(g_opts[i].name, name)) f = (unsigned char)((f | g_opts[i].set) & ~g_opts[i].clear);
    return f;
}

/* unsigned char __wine_dbg_get_channel_flags(struct __wine_debug_channel *) */
static uint32_t api_get_channel_flags(Ctx *c) {
    uint32_t ch = ARG(0);
    if (!valid(c, ch, 16)) return 0;
    unsigned char cur = c->mem[ch];
    if (!(cur & (1u << INIT))) return cur;
    char name[16];
    memcpy(name, c->mem + ch + 1, 15);
    name[15] = 0;
    unsigned char f = flags_for(name);
    c->mem[ch] = f; /* settled: the macros test it inline from now on */
    return f;
}

/* const char *__wine_dbg_strdup(const char *): a copy that lives a while. */
static uint32_t api_strdup(Ctx *c) {
    uint32_t s = ARG(0);
    if (!valid(c, s, 1)) return s;
    uint32_t n = 1;
    while (valid(c, s, n + 1) && c->mem[s + n - 1]) ++n;
    if (n > 1024) n = 1024;
    pthread_mutex_lock(&g_lock);
    if (!g_strings) g_strings = win32_guest_alloc(c, STRINGS_SIZE);
    uint32_t out = s;
    if (g_strings) {
        if (g_str_pos + n > STRINGS_SIZE) g_str_pos = 0;
        out = g_strings + g_str_pos;
        memcpy(c->mem + out, c->mem + s, n);
        c->mem[out + n - 1] = 0;
        g_str_pos += n;
    }
    pthread_mutex_unlock(&g_lock);
    return out;
}

static uint32_t guest_tid(Ctx *c) { return valid(c, c->fs, 0x28) ? ld(c, c->fs + 0x24, 4) : 0; }

/* int __wine_dbg_header(enum class, struct __wine_debug_channel *, const char *function) */
static uint32_t api_header(Ctx *c) {
    static const char *const names[] = {"fixme", "err", "warn", "trace"};
    uint32_t cls = ARG(0), ch = ARG(1), fn = ARG(2);
    if (cls > TRACE || !valid(c, ch, 16)) return (uint32_t)-1;
    if (!(c->mem[ch] & (1u << cls))) return (uint32_t)-1;
    char name[16], func[64] = "";
    memcpy(name, c->mem + ch + 1, 15);
    name[15] = 0;
    for (uint32_t i = 0; i < sizeof func - 1 && valid(c, fn, i + 1) && c->mem[fn + i]; ++i) func[i] = (char)c->mem[fn + i], func[i + 1] = 0;
    return (uint32_t)fprintf(stderr, "[wine] %04x:%s:%s:%s ", guest_tid(c), names[cls], name, func);
}

/* int __wine_dbg_output(const char *) */
static uint32_t api_output(Ctx *c) {
    uint32_t s = ARG(0), n = 0;
    while (valid(c, s, n + 1) && c->mem[s + n]) ++n;
    if (n) fwrite(c->mem + s, 1, n, stderr);
    return n;
}

const ApiDef ntdll_wine_debug_apis[] = {
    {"ntdll.dll", "__wine_dbg_get_channel_flags", -1, api_get_channel_flags},
    {"ntdll.dll", "__wine_dbg_strdup", -1, api_strdup},
    {"ntdll.dll", "__wine_dbg_header", -1, api_header},
    {"ntdll.dll", "__wine_dbg_output", -1, api_output},
};
const size_t ntdll_wine_debug_api_count = sizeof(ntdll_wine_debug_apis) / sizeof(ntdll_wine_debug_apis[0]);
