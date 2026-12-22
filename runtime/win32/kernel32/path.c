/* Guest DOS current directory and lexical path normalization. */
#include "../win32.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

int win32_full_path(const char *path, char *out, size_t capacity) {
    char combined[1024];
    int n;
    if (!path || !*path || !capacity) return 0;
    if (path[0] && path[1] == ':') {
        if (path[2] == '/' || path[2] == '\\') n = snprintf(combined, sizeof combined, "%s", path);
        else if ((path[0] | 32) == (g_current_dir[0] | 32))
            n = snprintf(combined, sizeof combined, "%s\\%s", g_current_dir, path + 2);
        else n = snprintf(combined, sizeof combined, "%c:\\%s", path[0], path + 2);
    } else if (path[0] == '/' || path[0] == '\\') {
        if (path[1] == '/' || path[1] == '\\') return 0; /* UNC mounts are not provided */
        n = snprintf(combined, sizeof combined, "%c:%s", g_current_dir[0], path);
    } else n = snprintf(combined, sizeof combined, "%s\\%s", g_current_dir, path);
    if (n < 0 || (size_t)n >= sizeof combined || capacity < 4) return 0;
    for (char *p = combined; *p; ++p) if (*p == '/') *p = '\\';
    size_t used = 3, depth = 0, starts[256];
    out[0] = combined[0] >= 'a' && combined[0] <= 'z' ? combined[0] - 32 : combined[0];
    out[1] = ':'; out[2] = '\\'; out[3] = 0;
    const char *p = combined + 3;
    while (*p) {
        while (*p == '\\') ++p;
        const char *start = p;
        while (*p && *p != '\\') ++p;
        size_t length = (size_t)(p - start);
        if (!length || (length == 1 && start[0] == '.')) continue;
        if (length == 2 && start[0] == '.' && start[1] == '.') {
            if (depth) used = starts[--depth];
            out[used] = 0; continue;
        }
        if (depth == 256 || used + (used > 3) + length >= capacity) return 0;
        starts[depth++] = used;
        if (used > 3) out[used++] = '\\';
        memcpy(out + used, start, length); used += length; out[used] = 0;
    }
    return 1;
}
/* ntdll/cdrom/drive.cpp: the disc image in D:, when one is mounted. */
int cd_image_mounted(void);
int cd_lookup(const char *path, uint32_t *extent, uint32_t *size, int *is_dir);

int win32_set_current_directory(Ctx *c, const char *path) {
    char full[sizeof g_current_dir], host[1024];
    if (!win32_full_path(path, full, sizeof full)) { g_last_err = 206; return 0; }
    if ((full[0] == 'D' || full[0] == 'd') && cd_image_mounted()) {
        /* A directory on the disc image: it exists only inside the ISO. */
        uint32_t extent, size; int is_dir = 0;
        if (!cd_lookup(full + 2, &extent, &size, &is_dir)) { g_last_err = 3; return 0; }
        if (!is_dir) { g_last_err = 267; return 0; }
    } else {
        if (!win32_resolve_path(full, host, sizeof host)) { g_last_err = 3; return 0; }
        struct stat info;
        if (stat(host, &info)) { g_last_err = 3; return 0; }
        if (!S_ISDIR(info.st_mode)) { g_last_err = 267; return 0; }
    }
    memcpy(g_current_dir, full, strlen(full) + 1);
    uint32_t params = ld(c, PEB_ADDR + 0x10, 4);
    if (params >= LOW && params < c->memsz && 48 <= c->memsz - params) {
        uint32_t text = ld(c, params + 0x28, 4), bytes = (uint32_t)strlen(full) * 2;
        uint32_t cap = ld(c, params + 0x26, 2);
        if (text >= LOW && text <= c->memsz && bytes + 2 <= cap && cap <= c->memsz - text) {
            for (unsigned i = 0; i <= bytes / 2; ++i) st(c, text + i * 2, (uint8_t)full[i], 2);
            st(c, params + 0x24, bytes, 2);
        }
    }
    return 1;
}
