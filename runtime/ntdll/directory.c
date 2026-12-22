/* FileBothDirectoryInformation over real directory streams, including DOS masks. */
#define _GNU_SOURCE
#include "ntdll.h"
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* A search over a host directory stream, or over a snapshot of a CD directory (iso). */
typedef struct { char name[256]; uint32_t size; int is_dir; } IsoEntry;
typedef struct { DIR *stream; char mask[256]; int started;
#ifdef _WIN32
                 char path[1024]; /* no dirfd: entries are stat'ed by path */
#endif
                 IsoEntry *iso; uint32_t iso_count, iso_next; int iso_loaded; } Search;
static Search searches[128];
static int range(Ctx *c, uint32_t p, uint32_t n) {
    return p >= LOW && p <= c->memsz && n <= c->memsz - p;
}
void ntdll_directory_close(uint32_t handle) {
    if (handle < 0x300 || handle >= 0x380) return;
    Search *s = &searches[handle - 0x300];
    if (s->stream) closedir(s->stream);
    free(s->iso);
    memset(s, 0, sizeof *s);
}
static unsigned lower(unsigned ch) { return ch >= 'A' && ch <= 'Z' ? ch + 'a' - 'A' : ch; }
typedef struct { const char *mask, *name; unsigned m, n, last_dot; int8_t memo[256][256]; } Match;
static int match_at(Match *s, unsigned m, unsigned n) {
    int8_t *memo = &s->memo[m][n];
    if (*memo >= 0) return *memo;
    if (m == s->m) return *memo = n == s->n;
    char ch = s->mask[m];
    int yes;
    if (ch == '*' || ch == '<') {
        yes = match_at(s, m + 1, n) || (n < s->n &&
            (ch == '*' || n != s->last_dot) && match_at(s, m, n + 1));
    } else if (ch == '>') {
        unsigned next = m + 1;
        if (n == s->n || s->name[n] == '.') {
            while (next < s->m && s->mask[next] == '>') ++next;
            yes = match_at(s, next, n);
        } else yes = match_at(s, next, n + 1);
    } else if (ch == '"') {
        yes = n == s->n ? match_at(s, m + 1, n) :
              s->name[n] == '.' && match_at(s, m + 1, n + 1);
    } else {
        yes = n < s->n && (ch == '?' || lower((unsigned char)ch) == lower((unsigned char)s->name[n])) &&
              match_at(s, m + 1, n + 1);
    }
    return *memo = yes;
}
static int matches(const char *mask, const char *name) {
    Match s = {.mask = mask, .name = name, .m = (unsigned)strlen(mask), .n = (unsigned)strlen(name), .last_dot = 256};
    if (s.m >= 256 || s.n >= 256) return 0;
    for (unsigned i = 0; i < s.n; ++i) if (name[i] == '.') s.last_dot = i;
    memset(s.memo, -1, sizeof s.memo);
    return match_at(&s, 0, 0);
}
typedef struct { IsoEntry *items; uint32_t count, cap; } IsoList;
static void iso_add(void *ctx, const char *name, uint32_t size, int is_dir) {
    IsoList *l = ctx;
    if (l->count == l->cap) {
        uint32_t cap = l->cap ? l->cap * 2 : 32;
        IsoEntry *n = realloc(l->items, cap * sizeof *n);
        if (!n) return;
        l->items = n; l->cap = cap;
    }
    IsoEntry *e = &l->items[l->count++];
    snprintf(e->name, sizeof e->name, "%s", name);
    e->size = size; e->is_dir = is_dir;
}

/* FileBothDirectoryInformation records for a CD directory. Like CDFS, "." and ".." are
 * listed in every directory except the root, and every entry is read-only. */
static uint32_t iso_query(Ctx *c, Search *s, const char *path, uint32_t iosb, uint32_t out, uint32_t cap, int single) {
    if (!s->iso_loaded) {
        IsoList l = {0};
        if (path[0] && path[strspn(path, "\\")]) { iso_add(&l, ".", 0, 1); iso_add(&l, "..", 0, 1); }
        if (!cd_list(path, iso_add, &l)) { free(l.items); return 0xc000000fu; }
        s->iso = l.items; s->iso_count = l.count; s->iso_next = 0; s->iso_loaded = 1;
    }
    uint32_t used = 0, previous = 0;
    while (s->iso_next < s->iso_count) {
        const IsoEntry *e = &s->iso[s->iso_next];
        if (!matches(s->mask, e->name)) { s->iso_next++; continue; }
        unsigned length = (unsigned)strlen(e->name);
        uint32_t record = (94 + length * 2 + 7) & ~7u;
        if (record > cap - used) {
            if (!used) return 0xc0000023u;
            break;
        }
        uint32_t p = out + used;
        memset(c->mem + p, 0, record);
        st64(c, p + 40, e->is_dir ? 0 : e->size);
        st64(c, p + 48, e->is_dir ? 0 : ((uint64_t)e->size + 2047u) & ~2047ull);
        st(c, p + 56, e->is_dir ? 0x11 : 0x01, 4); st(c, p + 60, length * 2, 4);
        for (unsigned i = 0; i < length; ++i) st(c, p + 94 + i * 2, (unsigned char)e->name[i], 2);
        if (used) st(c, out + previous, used - previous, 4);
        previous = used; used += record;
        s->iso_next++;
        if (single) break;
    }
    uint32_t status = used ? STATUS_SUCCESS : s->started ? 0x80000006u : 0xc000000fu;
    s->started = 1;
    st(c, iosb, status, 4); st(c, iosb + 4, used, 4);
    return status;
}

static uint64_t file_time(time_t seconds) { return ((uint64_t)seconds + 11644473600ull) * 10000000ull; }
static uint32_t api_NtQueryDirectoryFile(Ctx *c) {
    uint32_t handle = ARG(0), iosb = ARG(4), out = ARG(5), cap = ARG(6), cls = ARG(7), mask = ARG(9);
    char iso_path[512];
    int iso = ntdll_file_iso_dir(handle, iso_path, sizeof iso_path);
    if (iso < 0) return 0xC0000098u; /* STATUS_FILE_INVALID */
    if (iso) {
        if (!range(c, iosb, 8)) return STATUS_INVALID_PARAMETER;
        if (cls != 3 || ARG(1) || ARG(2)) return STATUS_NOT_IMPLEMENTED;
        if (!range(c, out, cap) || cap < 94) return STATUS_INVALID_PARAMETER;
        Search *s = &searches[handle - 0x300];
        if (!s->mask[0]) strcpy(s->mask, "*");
        if (ARG(10)) { s->iso_next = 0; s->started = 0; }
        if (mask && !s->started) {
            if (!range(c, mask, 8)) return STATUS_INVALID_PARAMETER;
            unsigned count = ld(c, mask, 2) / 2;
            uint32_t text = ld(c, mask + 4, 4);
            if (count >= sizeof s->mask || !range(c, text, count * 2)) return STATUS_INVALID_PARAMETER;
            for (unsigned i = 0; i < count; ++i) {
                unsigned ch = ld(c, text + i * 2, 2);
                if (ch > 127) return STATUS_NOT_IMPLEMENTED;
                s->mask[i] = (char)ch;
            }
            s->mask[count] = 0;
        }
        return iso_query(c, s, iso_path, iosb, out, cap, ARG(8) != 0);
    }
    int fd = ntdll_file_fd(handle);
    if (fd < 0 || handle < 0x300 || handle >= 0x380 || !range(c, iosb, 8)) return STATUS_INVALID_PARAMETER;
    if (cls != 3 || ARG(1) || ARG(2)) return STATUS_NOT_IMPLEMENTED;
    if (!range(c, out, cap) || cap < 94) return STATUS_INVALID_PARAMETER;
    Search *s = &searches[handle - 0x300];
    if (!s->stream) {
#ifdef _WIN32
        const char *dir = ntdll_file_host_path(handle);
        s->stream = dir ? opendir(dir) : NULL;
        if (!s->stream) return STATUS_INVALID_PARAMETER;
        snprintf(s->path, sizeof s->path, "%s", dir);
#else
        int duplicate = dup(fd);
        if (duplicate < 0) return STATUS_UNSUCCESSFUL;
        s->stream = fdopendir(duplicate);
        if (!s->stream) { close(duplicate); return STATUS_INVALID_PARAMETER; }
#endif
        strcpy(s->mask, "*");
    }
    if (ARG(10)) { rewinddir(s->stream); s->started = 0; }
    if (mask && !s->started) {
        if (!range(c, mask, 8)) return STATUS_INVALID_PARAMETER;
        unsigned count = ld(c, mask, 2) / 2;
        uint32_t text = ld(c, mask + 4, 4);
        if (count >= sizeof s->mask || !range(c, text, count * 2)) return STATUS_INVALID_PARAMETER;
        for (unsigned i = 0; i < count; ++i) {
            unsigned ch = ld(c, text + i * 2, 2);
            if (ch > 127) return STATUS_NOT_IMPLEMENTED;
            s->mask[i] = (char)ch;
        }
        s->mask[count] = 0;
    }
    uint32_t used = 0, previous = 0, status;
    struct dirent *entry;
    while (1) {
        long position = telldir(s->stream);
        entry = readdir(s->stream);
        if (!entry) break;
        if (!matches(s->mask, entry->d_name)) continue;
        struct stat sb;
#ifdef _WIN32
        char entry_path[1536];
        snprintf(entry_path, sizeof entry_path, "%s/%s", s->path, entry->d_name);
        if (stat(entry_path, &sb)) continue;
#else
        if (fstatat(dirfd(s->stream), entry->d_name, &sb, 0)) continue;
#endif
        unsigned length = (unsigned)strlen(entry->d_name);
        uint32_t record = (94 + length * 2 + 7) & ~7u;
        if (record > cap - used) {
            seekdir(s->stream, position);
            if (!used) return 0xc0000023u;
            break;
        }
        uint32_t p = out + used;
        memset(c->mem + p, 0, record);
        st64(c, p + 8, file_time(sb.st_ctime)); st64(c, p + 16, file_time(sb.st_atime));
        st64(c, p + 24, file_time(sb.st_mtime)); st64(c, p + 32, file_time(sb.st_ctime));
        st64(c, p + 40, (uint64_t)sb.st_size); st64(c, p + 48, NT_STAT_ALLOC(sb));
        st(c, p + 56, S_ISDIR(sb.st_mode) ? 0x10 : 0x20, 4); st(c, p + 60, length * 2, 4);
        for (unsigned i = 0; i < length; ++i) st(c, p + 94 + i * 2, (unsigned char)entry->d_name[i], 2);
        if (used) st(c, out + previous, used - previous, 4);
        previous = used; used += record;
        if (ARG(8)) break;
    }
    status = used ? STATUS_SUCCESS : s->started ? 0x80000006u : 0xc000000fu;
    s->started = 1;
    st(c, iosb, status, 4); st(c, iosb + 4, used, 4);
    return status;
}
const ApiDef ntdll_directory_apis[] = {
    {"ntdll.dll", "NtQueryDirectoryFile", 11, api_NtQueryDirectoryFile},
};
const size_t ntdll_directory_api_count = sizeof ntdll_directory_apis / sizeof ntdll_directory_apis[0];
