/* ntdll/reg.c: the NT registry (Nt*Key, RtlOpenCurrentUser) as an in-memory key tree.
 *
 * Wine's kernelbase and advapi32 implement Reg* on top of these calls. The tree starts
 * with a minimal Windows skeleton plus the entries the port compiles in (ntdll/registry.h).
 * Names compare case-insensitively; subkeys enumerate in sorted order, values in creation
 * order, as on Windows. Nothing is written to disk. */
#include "ntdll.h"
#include "registry.h"
#include <pthread.h>
#include <stdio.h>
#include <strings.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define STATUS_BUFFER_OVERFLOW        0x80000005u
#define STATUS_NO_MORE_ENTRIES        0x8000001Au
#define STATUS_INVALID_HANDLE         0xC0000008u
#define STATUS_BUFFER_TOO_SMALL       0xC0000023u
#define STATUS_OBJECT_PATH_SYNTAX_BAD 0xC000003Bu
#define STATUS_INSUFFICIENT_RESOURCES 0xC000009Au
#define STATUS_CANNOT_DELETE          0xC0000121u
#define STATUS_KEY_DELETED            0xC000017Cu
#define STATUS_INVALID_INFO_CLASS     0xC0000003u
#define STATUS_ACCESS_DENIED          0xC0000022u
#define STATUS_OBJECT_NAME_COLLISION  0xC0000035u

#define REG_HANDLE_BASE 0x52000000u
#define REG_MAX_HANDLES 4096u
#define CURRENT_USER_SID "S-1-5-21-0-0-0-1000"

typedef struct {
    uint16_t *name; uint32_t nlen;  /* UTF-16 code units */
    uint32_t type;
    uint8_t *data; uint32_t size;
} RegValue;

typedef struct RegKey {
    uint16_t *name; uint32_t nlen;
    uint16_t *cls; uint32_t clen;
    struct RegKey *parent;
    struct RegKey **subs; uint32_t nsubs, subcap;
    RegValue *vals; uint32_t nvals, valcap;
    uint64_t mtime;
    int deleted;
} RegKey;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;
static RegKey *g_root;
static RegKey *g_handles[REG_MAX_HANDLES];

extern const FlRegEntry fl_registry[] __attribute__((weak));

/* ---------- names ---------- */

static uint16_t up16(uint16_t ch) {
    if (ch >= 'a' && ch <= 'z') return (uint16_t)(ch - 32);
    if (ch >= 0xe0 && ch <= 0xfe && ch != 0xf7) return (uint16_t)(ch - 32);
    return ch;
}

static int name_cmp(const uint16_t *a, uint32_t al, const uint16_t *b, uint32_t bl) {
    for (uint32_t i = 0; i < al && i < bl; ++i) {
        uint16_t x = up16(a[i]), y = up16(b[i]);
        if (x != y) return x < y ? -1 : 1;
    }
    return al == bl ? 0 : (al < bl ? -1 : 1);
}

static uint16_t *dup16(const uint16_t *s, uint32_t n) {
    uint16_t *p = malloc((n ? n : 1) * 2u);
    if (p && n) memcpy(p, s, n * 2u);
    return p;
}

/* UTF-8 -> UTF-16 (BMP and surrogate pairs). Returns code units written, excluding NUL. */
static uint32_t utf8_to16(const char *s, uint16_t *out, uint32_t cap) {
    uint32_t n = 0;
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        uint32_t cp = *p++;
        if (cp >= 0xf0 && p[0] && p[1] && p[2]) { cp = ((cp & 7u) << 18) | ((p[0] & 63u) << 12) | ((p[1] & 63u) << 6) | (p[2] & 63u); p += 3; }
        else if (cp >= 0xe0 && p[0] && p[1]) { cp = ((cp & 15u) << 12) | ((p[0] & 63u) << 6) | (p[1] & 63u); p += 2; }
        else if (cp >= 0xc0 && p[0]) { cp = ((cp & 31u) << 6) | (p[0] & 63u); p += 1; }
        if (cp >= 0x10000u) {
            if (n + 2 > cap) break;
            cp -= 0x10000u;
            out[n++] = (uint16_t)(0xd800u + (cp >> 10));
            out[n++] = (uint16_t)(0xdc00u + (cp & 0x3ffu));
        } else {
            if (n + 1 > cap) break;
            out[n++] = (uint16_t)cp;
        }
    }
    return n;
}

static uint64_t now_filetime(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return ((uint64_t)ts.tv_sec + 11644473600ull) * 10000000ull + (uint64_t)ts.tv_nsec / 100ull;
}

/* ---------- tree ---------- */

static RegKey *key_new(RegKey *parent, const uint16_t *name, uint32_t nlen) {
    RegKey *k = calloc(1, sizeof *k);
    if (!k) return NULL;
    k->name = dup16(name, nlen);
    k->nlen = nlen;
    k->parent = parent;
    k->mtime = now_filetime();
    if (parent) {
        if (parent->nsubs == parent->subcap) {
            uint32_t cap = parent->subcap ? parent->subcap * 2u : 8u;
            RegKey **s = realloc(parent->subs, cap * sizeof *s);
            if (!s) { free(k->name); free(k); return NULL; }
            parent->subs = s; parent->subcap = cap;
        }
        uint32_t at = 0;
        while (at < parent->nsubs && name_cmp(parent->subs[at]->name, parent->subs[at]->nlen, name, nlen) < 0) ++at;
        memmove(parent->subs + at + 1, parent->subs + at, (parent->nsubs - at) * sizeof *parent->subs);
        parent->subs[at] = k;
        parent->nsubs++;
        parent->mtime = k->mtime;
    }
    return k;
}

static RegKey *key_child(RegKey *k, const uint16_t *name, uint32_t nlen) {
    for (uint32_t i = 0; i < k->nsubs; ++i)
        if (!name_cmp(k->subs[i]->name, k->subs[i]->nlen, name, nlen)) return k->subs[i];
    return NULL;
}

static RegValue *key_value(RegKey *k, const uint16_t *name, uint32_t nlen) {
    for (uint32_t i = 0; i < k->nvals; ++i)
        if (!name_cmp(k->vals[i].name, k->vals[i].nlen, name, nlen)) return &k->vals[i];
    return NULL;
}

static int key_set_value(RegKey *k, const uint16_t *name, uint32_t nlen, uint32_t type, const uint8_t *data, uint32_t size) {
    uint8_t *copy = malloc(size ? size : 1);
    if (!copy) return 0;
    if (size) memcpy(copy, data, size);
    RegValue *v = key_value(k, name, nlen);
    if (!v) {
        if (k->nvals == k->valcap) {
            uint32_t cap = k->valcap ? k->valcap * 2u : 8u;
            RegValue *nv = realloc(k->vals, cap * sizeof *nv);
            if (!nv) { free(copy); return 0; }
            k->vals = nv; k->valcap = cap;
        }
        v = &k->vals[k->nvals++];
        v->name = dup16(name, nlen);
        v->nlen = nlen;
    } else {
        free(v->data);
    }
    v->type = type;
    v->data = copy;
    v->size = size;
    k->mtime = now_filetime();
    return 1;
}

/* Walk/create a backslash-separated UTF-16 path below k. */
static RegKey *key_walk(RegKey *k, const uint16_t *path, uint32_t len, int create) {
    uint32_t i = 0;
    while (k && i < len) {
        while (i < len && path[i] == '\\') ++i;
        if (i >= len) break;
        uint32_t s = i;
        while (i < len && path[i] != '\\') ++i;
        RegKey *c = key_child(k, path + s, i - s);
        if (!c && create) c = key_new(k, path + s, i - s);
        k = c;
    }
    return k;
}

static RegKey *key_walk8_from(RegKey *k, const char *path) {
    uint16_t buf[512];
    uint32_t n = utf8_to16(path, buf, 512);
    return key_walk(k, buf, n, 1);
}

static RegKey *key_walk8(const char *path, int create) {
    uint16_t buf[512];
    uint32_t n = utf8_to16(path, buf, 512);
    return key_walk(g_root, buf, n, create);
}

/* "HKLM\..." / "HKCU\..." (or the HKEY_ spellings) -> key, created on demand. */
static RegKey *seed_key(const char *spec) {
    static const struct { const char *prefix; const char *path; } roots[] = {
        {"HKEY_LOCAL_MACHINE", "Machine"}, {"HKLM", "Machine"},
        {"HKEY_CURRENT_USER", "User\\" CURRENT_USER_SID}, {"HKCU", "User\\" CURRENT_USER_SID},
        {"HKEY_USERS", "User"}, {"HKU", "User"},
        {"HKEY_CLASSES_ROOT", "Machine\\Software\\Classes"}, {"HKCR", "Machine\\Software\\Classes"},
    };
    for (size_t r = 0; r < sizeof roots / sizeof roots[0]; ++r) {
        size_t pl = strlen(roots[r].prefix);
        if (!strncasecmp(spec, roots[r].prefix, pl) && (spec[pl] == '\\' || !spec[pl])) {
            RegKey *k = key_walk8(roots[r].path, 1);
            return spec[pl] ? key_walk8_from(k, spec + pl + 1) : k;
        }
    }
    fprintf(stderr, "flatlift: registry entry key '%s' must start with HKLM, HKCU, HKU or HKCR\n", spec);
    exit(1);
}

static void reg_init(void) {
    static const uint16_t registry[] = {'R','E','G','I','S','T','R','Y'};
    g_root = key_new(NULL, registry, 8);
    static const char *skeleton[] = {
        "MACHINE", "MACHINE\\HARDWARE", "MACHINE\\SOFTWARE", "MACHINE\\SOFTWARE\\Classes",
        "MACHINE\\SOFTWARE\\Microsoft\\Windows\\CurrentVersion",
        "MACHINE\\SYSTEM\\CurrentControlSet\\Control",
        "USER", "USER\\.DEFAULT", "USER\\" CURRENT_USER_SID "\\Software",
    };
    for (size_t i = 0; i < sizeof skeleton / sizeof skeleton[0]; ++i) key_walk8(skeleton[i], 1);
    if (!fl_registry) return;
    for (const FlRegEntry *e = fl_registry; e->key; ++e) {
        RegKey *k = seed_key(e->key);
        if (!e->name) continue;
        uint16_t name[256];
        uint32_t nlen = utf8_to16(e->name, name, 256);
        if (e->type == 1u || e->type == 2u) {
            uint16_t text[2048];
            uint32_t n = utf8_to16(e->str ? e->str : "", text, 2047);
            text[n++] = 0;
            key_set_value(k, name, nlen, e->type, (const uint8_t *)text, n * 2u);
        } else if (e->type == 4u) {
            uint8_t d[4] = {(uint8_t)e->dword, (uint8_t)(e->dword >> 8), (uint8_t)(e->dword >> 16), (uint8_t)(e->dword >> 24)};
            key_set_value(k, name, nlen, 4u, d, 4);
        } else {
            key_set_value(k, name, nlen, e->type, (const uint8_t *)e->bin, e->bin_size);
        }
    }
}

/* ---------- handles ---------- */

static RegKey *handle_key(uint32_t h) {
    if (h < REG_HANDLE_BASE || (h & 3u)) return NULL;
    uint32_t i = (h - REG_HANDLE_BASE) >> 2;
    return i < REG_MAX_HANDLES ? g_handles[i] : NULL;
}

static uint32_t handle_new(RegKey *k) {
    for (uint32_t i = 0; i < REG_MAX_HANDLES; ++i)
        if (!g_handles[i]) { g_handles[i] = k; return REG_HANDLE_BASE + (i << 2); }
    return 0;
}

int nt_registry_close(uint32_t h) {
    pthread_mutex_lock(&g_lock);
    int ok = handle_key(h) != NULL;
    if (ok) g_handles[(h - REG_HANDLE_BASE) >> 2] = NULL;
    pthread_mutex_unlock(&g_lock);
    return ok;
}

/* ---------- guest helpers ---------- */

/* Read a guest UNICODE_STRING into buf (cap code units). Returns length, or -1 if unreadable. */
static int read_us(Ctx *c, uint32_t us, uint16_t *buf, uint32_t cap) {
    if (!us) return 0;
    if (us < LOW || us + 8 > c->memsz) return -1;
    uint32_t len = ld(c, us, 2) / 2u, p = ld(c, us + 4, 4);
    if (len > cap) return -1;
    if (len && (p < LOW || p + len * 2u > c->memsz)) return -1;
    for (uint32_t i = 0; i < len; ++i) buf[i] = (uint16_t)ld(c, p + 2u * i, 2);
    return (int)len;
}

/* Resolve OBJECT_ATTRIBUTES to (start key, relative path). */
static uint32_t oa_target(Ctx *c, uint32_t oa, RegKey **start, uint16_t *path, uint32_t *plen) {
    if (oa < LOW || oa + 24 > c->memsz) return STATUS_INVALID_PARAMETER;
    uint32_t root = ld(c, oa + 4, 4);
    int n = read_us(c, ld(c, oa + 8, 4), path, 1024);
    if (n < 0) return STATUS_INVALID_PARAMETER;
    while (n > 0 && path[n - 1] == '\\') --n;
    if (root) {
        RegKey *k = handle_key(root);
        if (!k) return STATUS_INVALID_HANDLE;
        if (k->deleted) return STATUS_KEY_DELETED;
        if (n && path[0] == '\\') return STATUS_OBJECT_PATH_SYNTAX_BAD;
        *start = k;
        *plen = (uint32_t)n;
        return STATUS_SUCCESS;
    }
    static const uint16_t prefix[] = {'\\','R','E','G','I','S','T','R','Y'};
    if (n < 9 || name_cmp(path, 9, prefix, 9) || (n > 9 && path[9] != '\\')) return STATUS_OBJECT_PATH_SYNTAX_BAD;
    memmove(path, path + 9, (size_t)(n - 9) * 2u);
    *start = g_root;
    *plen = (uint32_t)(n - 9);
    return STATUS_SUCCESS;
}

/* Copy a fixed header plus variable tail to the guest with NT's partial-copy rules. */
static uint32_t put_info(Ctx *c, uint32_t out, uint32_t cap, uint32_t res, const uint8_t *buf, uint32_t fixed, uint32_t total) {
    if (res >= LOW && res + 4 <= c->memsz) st(c, res, total, 4);
    if (cap < fixed) return STATUS_BUFFER_TOO_SMALL;
    uint32_t n = total < cap ? total : cap;
    if (out < LOW || out + n > c->memsz) return STATUS_INVALID_PARAMETER;
    memcpy(c->mem + out, buf, n);
    return total > cap ? STATUS_BUFFER_OVERFLOW : STATUS_SUCCESS;
}

static void w32(uint8_t *b, uint32_t off, uint32_t v) { memcpy(b + off, &v, 4); }
static void w64(uint8_t *b, uint32_t off, uint64_t v) { memcpy(b + off, &v, 8); }

static uint32_t full_path(const RegKey *k, uint16_t *out, uint32_t cap) {
    const RegKey *chain[64]; uint32_t depth = 0;
    for (const RegKey *p = k; p && depth < 64; p = p->parent) chain[depth++] = p;
    uint32_t n = 0;
    while (depth--) {
        if (n + 1 + chain[depth]->nlen > cap) break;
        out[n++] = '\\';
        memcpy(out + n, chain[depth]->name, chain[depth]->nlen * 2u);
        n += chain[depth]->nlen;
    }
    return n;
}

/* KEY_*_INFORMATION for key k (classes 0..4). Returns NTSTATUS. */
static uint32_t key_info(Ctx *c, RegKey *k, uint32_t cls, uint32_t out, uint32_t cap, uint32_t res) {
    uint32_t max_name = 0, max_class = 0, max_vname = 0, max_vdata = 0;
    for (uint32_t i = 0; i < k->nsubs; ++i) {
        if (k->subs[i]->nlen * 2u > max_name) max_name = k->subs[i]->nlen * 2u;
        if (k->subs[i]->clen * 2u > max_class) max_class = k->subs[i]->clen * 2u;
    }
    for (uint32_t i = 0; i < k->nvals; ++i) {
        if (k->vals[i].nlen * 2u > max_vname) max_vname = k->vals[i].nlen * 2u;
        if (k->vals[i].size > max_vdata) max_vdata = k->vals[i].size;
    }
    static uint8_t buf[65536];
    memset(buf, 0, 64);
    uint32_t fixed, total;
    switch (cls) {
    case 0: /* KeyBasicInformation */
        fixed = 16; total = fixed + k->nlen * 2u;
        w64(buf, 0, k->mtime); w32(buf, 12, k->nlen * 2u);
        memcpy(buf + 16, k->name, k->nlen * 2u);
        break;
    case 1: /* KeyNodeInformation */
        fixed = 24; total = fixed + k->nlen * 2u + k->clen * 2u;
        w64(buf, 0, k->mtime);
        w32(buf, 12, k->clen ? fixed + k->nlen * 2u : 0xffffffffu); w32(buf, 16, k->clen * 2u);
        w32(buf, 20, k->nlen * 2u);
        memcpy(buf + 24, k->name, k->nlen * 2u);
        memcpy(buf + 24 + k->nlen * 2u, k->cls, k->clen * 2u);
        break;
    case 2: /* KeyFullInformation */
        fixed = 44; total = fixed + k->clen * 2u;
        w64(buf, 0, k->mtime);
        w32(buf, 12, k->clen ? fixed : 0xffffffffu); w32(buf, 16, k->clen * 2u);
        w32(buf, 20, k->nsubs); w32(buf, 24, max_name); w32(buf, 28, max_class);
        w32(buf, 32, k->nvals); w32(buf, 36, max_vname); w32(buf, 40, max_vdata);
        memcpy(buf + 44, k->cls, k->clen * 2u);
        break;
    case 3: { /* KeyNameInformation: full path */
        uint16_t path[4096];
        uint32_t n = full_path(k, path, 4096);
        fixed = 4; total = fixed + n * 2u;
        w32(buf, 0, n * 2u);
        memcpy(buf + 4, path, n * 2u);
        break;
    }
    case 4: /* KeyCachedInformation */
        fixed = total = 36;
        w64(buf, 0, k->mtime); w32(buf, 12, k->nsubs); w32(buf, 16, max_name);
        w32(buf, 20, k->nvals); w32(buf, 24, max_vname); w32(buf, 28, max_vdata); w32(buf, 32, k->nlen * 2u);
        break;
    default:
        return STATUS_INVALID_INFO_CLASS;
    }
    if (total > sizeof buf) return STATUS_INSUFFICIENT_RESOURCES;
    return put_info(c, out, cap, res, buf, fixed, total);
}

/* KEY_VALUE_*_INFORMATION for value v (classes 0..2). */
static uint32_t value_info(Ctx *c, const RegValue *v, uint32_t cls, uint32_t out, uint32_t cap, uint32_t res) {
    uint32_t fixed, total, need = 20u + v->nlen * 2u + v->size + 8u;
    uint8_t *buf = calloc(1, need);
    if (!buf) return STATUS_NO_MEMORY;
    switch (cls) {
    case 0: /* KeyValueBasicInformation */
        fixed = 12; total = fixed + v->nlen * 2u;
        w32(buf, 4, v->type); w32(buf, 8, v->nlen * 2u);
        memcpy(buf + 12, v->name, v->nlen * 2u);
        break;
    case 1: { /* KeyValueFullInformation: data follows the name */
        fixed = 20;
        uint32_t data_off = fixed + v->nlen * 2u;
        total = data_off + v->size;
        w32(buf, 4, v->type); w32(buf, 8, data_off); w32(buf, 12, v->size); w32(buf, 16, v->nlen * 2u);
        memcpy(buf + 20, v->name, v->nlen * 2u);
        memcpy(buf + data_off, v->data, v->size);
        break;
    }
    case 2: /* KeyValuePartialInformation */
        fixed = 12; total = fixed + v->size;
        w32(buf, 4, v->type); w32(buf, 8, v->size);
        memcpy(buf + 12, v->data, v->size);
        break;
    default:
        free(buf);
        return STATUS_INVALID_INFO_CLASS;
    }
    uint32_t st_ = put_info(c, out, cap, res, buf, fixed, total);
    free(buf);
    return st_;
}

#define LOCKED(expr) do { pthread_once(&g_once, reg_init); pthread_mutex_lock(&g_lock); uint32_t r_ = (expr); pthread_mutex_unlock(&g_lock); return r_; } while (0)

static uint32_t get_open_key(uint32_t h, RegKey **k) {
    *k = handle_key(h);
    if (!*k) return STATUS_INVALID_HANDLE;
    return (*k)->deleted ? STATUS_KEY_DELETED : STATUS_SUCCESS;
}

/* ---------- APIs ---------- */

static uint32_t open_key(Ctx *c, uint32_t out, uint32_t oa) {
    if (out < LOW || out + 4 > c->memsz) return STATUS_INVALID_PARAMETER;
    st(c, out, 0, 4);
    RegKey *start; static uint16_t path[1024]; uint32_t n;
    uint32_t s = oa_target(c, oa, &start, path, &n);
    if (s) return s;
    RegKey *k = key_walk(start, path, n, 0);
    if (!k) return STATUS_OBJECT_NAME_NOT_FOUND;
    uint32_t h = handle_new(k);
    if (!h) return STATUS_INSUFFICIENT_RESOURCES;
    st(c, out, h, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_NtOpenKey(Ctx *c)   { LOCKED(open_key(c, ARG(0), ARG(2))); }
static uint32_t api_NtOpenKeyEx(Ctx *c) { LOCKED(open_key(c, ARG(0), ARG(2))); }

/* NtCreateKey(out, access, oa, title, class, options, disposition): the parent must exist. */
static uint32_t create_key(Ctx *c) {
    uint32_t out = ARG(0), oa = ARG(2), cls = ARG(4), disp = ARG(6);
    if (out < LOW || out + 4 > c->memsz) return STATUS_INVALID_PARAMETER;
    st(c, out, 0, 4);
    RegKey *start; static uint16_t path[1024]; uint32_t n;
    uint32_t s = oa_target(c, oa, &start, path, &n);
    if (s) return s;
    uint32_t created = 0;
    RegKey *k = key_walk(start, path, n, 0);
    if (!k) {
        uint32_t last = n;
        while (last > 0 && path[last - 1] != '\\') --last;
        RegKey *parent = key_walk(start, path, last, 0);
        if (!parent || n == last) return STATUS_OBJECT_NAME_NOT_FOUND;
        k = key_new(parent, path + last, n - last);
        if (!k) return STATUS_NO_MEMORY;
        uint16_t cbuf[256];
        int cl = read_us(c, cls, cbuf, 256);
        if (cl > 0) { k->cls = dup16(cbuf, (uint32_t)cl); k->clen = (uint32_t)cl; }
        created = 1;
    }
    uint32_t h = handle_new(k);
    if (!h) return STATUS_INSUFFICIENT_RESOURCES;
    st(c, out, h, 4);
    if (disp >= LOW && disp + 4 <= c->memsz) st(c, disp, created ? 1u : 2u, 4); /* REG_CREATED_NEW_KEY / REG_OPENED_EXISTING_KEY */
    return STATUS_SUCCESS;
}
static uint32_t api_NtCreateKey(Ctx *c) { LOCKED(create_key(c)); }

static uint32_t query_value(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint16_t name[512]; int n = read_us(c, ARG(1), name, 512);
    if (n < 0) return STATUS_INVALID_PARAMETER;
    RegValue *v = key_value(k, name, (uint32_t)n);
    if (!v) return STATUS_OBJECT_NAME_NOT_FOUND;
    return value_info(c, v, ARG(2), ARG(3), ARG(4), ARG(5));
}
static uint32_t api_NtQueryValueKey(Ctx *c) { LOCKED(query_value(c)); }

static uint32_t set_value(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint16_t name[512]; int n = read_us(c, ARG(1), name, 512);
    if (n < 0) return STATUS_INVALID_PARAMETER;
    uint32_t type = ARG(3), data = ARG(4), size = ARG(5);
    if (size && (data < LOW || data + size > c->memsz)) return STATUS_INVALID_PARAMETER;
    return key_set_value(k, name, (uint32_t)n, type, c->mem + data, size) ? STATUS_SUCCESS : STATUS_NO_MEMORY;
}
static uint32_t api_NtSetValueKey(Ctx *c) { LOCKED(set_value(c)); }

static uint32_t delete_value(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint16_t name[512]; int n = read_us(c, ARG(1), name, 512);
    if (n < 0) return STATUS_INVALID_PARAMETER;
    RegValue *v = key_value(k, name, (uint32_t)n);
    if (!v) return STATUS_OBJECT_NAME_NOT_FOUND;
    free(v->name); free(v->data);
    uint32_t i = (uint32_t)(v - k->vals);
    memmove(k->vals + i, k->vals + i + 1, (k->nvals - i - 1) * sizeof *k->vals);
    k->nvals--;
    k->mtime = now_filetime();
    return STATUS_SUCCESS;
}
static uint32_t api_NtDeleteValueKey(Ctx *c) { LOCKED(delete_value(c)); }

/* A key with subkeys cannot be deleted. Open handles to it then fail with STATUS_KEY_DELETED. */
static uint32_t delete_key(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    if (k->nsubs || !k->parent || k->parent == g_root) return STATUS_CANNOT_DELETE;
    RegKey *p = k->parent;
    for (uint32_t i = 0; i < p->nsubs; ++i) {
        if (p->subs[i] == k) {
            memmove(p->subs + i, p->subs + i + 1, (p->nsubs - i - 1) * sizeof *p->subs);
            p->nsubs--;
            break;
        }
    }
    p->mtime = now_filetime();
    k->deleted = 1; /* memory stays: other handles may still name it */
    return STATUS_SUCCESS;
}
static uint32_t api_NtDeleteKey(Ctx *c) { LOCKED(delete_key(c)); }

static uint32_t enum_key(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint32_t idx = ARG(1);
    if (idx >= k->nsubs) return STATUS_NO_MORE_ENTRIES;
    return key_info(c, k->subs[idx], ARG(2), ARG(3), ARG(4), ARG(5));
}
static uint32_t api_NtEnumerateKey(Ctx *c) { LOCKED(enum_key(c)); }

static uint32_t enum_value(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint32_t idx = ARG(1);
    if (idx >= k->nvals) return STATUS_NO_MORE_ENTRIES;
    return value_info(c, &k->vals[idx], ARG(2), ARG(3), ARG(4), ARG(5));
}
static uint32_t api_NtEnumerateValueKey(Ctx *c) { LOCKED(enum_value(c)); }

static uint32_t query_key(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    return key_info(c, k, ARG(1), ARG(2), ARG(3), ARG(4));
}
static uint32_t api_NtQueryKey(Ctx *c) { LOCKED(query_key(c)); }

/* NtRenameKey(key, new_name): a sibling with that name already existing is a collision. */
static uint32_t rename_key(Ctx *c) {
    RegKey *k; uint32_t s = get_open_key(ARG(0), &k);
    if (s) return s;
    uint16_t name[256]; int n = read_us(c, ARG(1), name, 256);
    if (n <= 0) return STATUS_INVALID_PARAMETER;
    for (int i = 0; i < n; ++i) if (name[i] == '\\') return STATUS_INVALID_PARAMETER;
    RegKey *p = k->parent;
    if (!p || p == g_root) return STATUS_ACCESS_DENIED;
    RegKey *other = key_child(p, name, (uint32_t)n);
    if (other && other != k) return STATUS_OBJECT_NAME_COLLISION;
    uint16_t *nn = dup16(name, (uint32_t)n);
    if (!nn) return STATUS_NO_MEMORY;
    free(k->name); k->name = nn; k->nlen = (uint32_t)n;
    uint32_t i = 0;
    while (p->subs[i] != k) ++i;
    memmove(p->subs + i, p->subs + i + 1, (p->nsubs - i - 1) * sizeof *p->subs);
    uint32_t at = 0;
    while (at < p->nsubs - 1 && name_cmp(p->subs[at]->name, p->subs[at]->nlen, nn, (uint32_t)n) < 0) ++at;
    memmove(p->subs + at + 1, p->subs + at, (p->nsubs - 1 - at) * sizeof *p->subs);
    p->subs[at] = k;
    k->mtime = p->mtime = now_filetime();
    return STATUS_SUCCESS;
}
static uint32_t api_NtRenameKey(Ctx *c) { LOCKED(rename_key(c)); }

/* The registry is held in memory only; there is nothing to flush. */
static uint32_t flush_key(Ctx *c) { RegKey *k; return get_open_key(ARG(0), &k); }
static uint32_t api_NtFlushKey(Ctx *c) { LOCKED(flush_key(c)); }

/* RtlOpenCurrentUser(access, out): \Registry\User\<sid> of the single guest user. */
static uint32_t open_current_user(Ctx *c) {
    uint32_t out = ARG(1);
    if (out < LOW || out + 4 > c->memsz) return STATUS_INVALID_PARAMETER;
    RegKey *k = key_walk8("USER\\" CURRENT_USER_SID, 0);
    uint32_t h = k ? handle_new(k) : 0;
    if (!h) return STATUS_INSUFFICIENT_RESOURCES;
    st(c, out, h, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_RtlOpenCurrentUser(Ctx *c) { LOCKED(open_current_user(c)); }

const ApiDef ntdll_reg_apis[] = {
    {"ntdll.dll", "NtOpenKey", 3, api_NtOpenKey},
    {"ntdll.dll", "NtOpenKeyEx", 4, api_NtOpenKeyEx},
    {"ntdll.dll", "NtCreateKey", 7, api_NtCreateKey},
    {"ntdll.dll", "NtQueryValueKey", 6, api_NtQueryValueKey},
    {"ntdll.dll", "NtSetValueKey", 6, api_NtSetValueKey},
    {"ntdll.dll", "NtDeleteValueKey", 2, api_NtDeleteValueKey},
    {"ntdll.dll", "NtDeleteKey", 1, api_NtDeleteKey},
    {"ntdll.dll", "NtEnumerateKey", 6, api_NtEnumerateKey},
    {"ntdll.dll", "NtEnumerateValueKey", 6, api_NtEnumerateValueKey},
    {"ntdll.dll", "NtQueryKey", 5, api_NtQueryKey},
    {"ntdll.dll", "NtFlushKey", 1, api_NtFlushKey},
    {"ntdll.dll", "NtRenameKey", 2, api_NtRenameKey},
    {"ntdll.dll", "RtlOpenCurrentUser", 2, api_RtlOpenCurrentUser},
};
const size_t ntdll_reg_api_count = sizeof(ntdll_reg_apis) / sizeof(ntdll_reg_apis[0]);
