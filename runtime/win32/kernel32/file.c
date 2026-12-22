/* kernel32/file.c: case-insensitive path resolver + Win32 file I/O. */
#define _GNU_SOURCE
#include "../win32.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct { int used; int fd; } WinFile;
static WinFile g_files[128];

int win32_resolve_path(const char *gpath, char *out, size_t outsz) {
    char clean[512];
    char absolute[1024];
    if (!win32_full_path(gpath, absolute, sizeof absolute)) { if (outsz) out[0] = 0; return 0; }
    const char *p = absolute;
    const char *root = g_game_dir;
    int game_drive = 1;
    if (p[0] && p[1] == ':') {
        if (p[0] == 'd' || p[0] == 'D') {
            root = win32_cd_root(); game_drive = 0;
            if (!root || !*root) { if (outsz) out[0] = 0; return 0; }
        } else if (p[0] != 'C' && p[0] != 'c') { if (outsz) out[0] = 0; return 0; }
        p += 2;
    }
    size_t clean_length = strlen(p);
    if (clean_length >= sizeof clean) { if (outsz) out[0] = 0; return 0; }
    memcpy(clean, p, clean_length + 1);
    for (char *q = clean; *q; ++q) if (*q == '\\') *q = '/';
    p = clean;
    if (game_drive && !strcasecmp(p, "/Game")) p += 5;
    else if (game_drive && !strncasecmp(p, "/Game/", 6)) p += 6;
    while (*p == '/') p++;

    snprintf(out, outsz, "%s", root);
    char *saveptr = NULL;
    int all_found = 1;
    for (char *tok = strtok_r((char *)p, "/", &saveptr); tok; tok = strtok_r(NULL, "/", &saveptr)) {
        if (!strcmp(tok, ".") || !strcmp(tok, "..")) continue;
        char next[1024];
        if (!all_found) {
            /* The path already contains a nonexistent component.  Preserve the
             * remaining suffix so callers see the real target path and fail
             * with path-not-found instead of creating a file at an ancestor. */
            snprintf(next, sizeof next, "%s/%s", out, tok);
            snprintf(out, outsz, "%s", next);
            continue;
        }
        snprintf(next, sizeof next, "%s/%s", out, tok);
        struct stat sb;
        if (stat(next, &sb) == 0) { snprintf(out, outsz, "%s", next); continue; }
        DIR *d = opendir(out);
        int found = 0;
        if (d) {
            struct dirent *de;
            while ((de = readdir(d))) {
                if (!strcasecmp(de->d_name, tok)) {
                    snprintf(next, sizeof next, "%s/%s", out, de->d_name);
                    snprintf(out, outsz, "%s", next);
                    found = 1;
                    break;
                }
            }
            closedir(d);
        }
        if (!found) {
            snprintf(next, sizeof next, "%s/%s", out, tok);
            snprintf(out, outsz, "%s", next);
            all_found = 0;
        }
    }
    return all_found;
}

static uint32_t api_GetStdHandle(Ctx *c) {
    uint32_t h = ARG(0);
    if (h == 0xfffffff6u) return 0x10;
    if (h == 0xfffffff5u) return 0x11;
    if (h == 0xfffffff4u) return 0x12;
    return 0xffffffffu;
}
static uint32_t api_GetFileType(Ctx *c)    { (void)c; return 2; }
static uint32_t api_SetHandleCount(Ctx *c) { return ARG(0); }
static uint32_t api_GetFileAttributesA(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p >= c->memsz) return 0xffffffffu;
    char hostp[1024];
    if (!win32_resolve_path((const char *)(c->mem + p), hostp, sizeof hostp)) return 0xffffffffu;
    struct stat sb;
    if (stat(hostp, &sb) != 0) return 0xffffffffu;
    return S_ISDIR(sb.st_mode) ? 0x10u : 0x80u;
}
static uint32_t api_CreateFileA(Ctx *c) {
    uint32_t p = ARG(0), access = ARG(1), disp = ARG(4);
    if (p < LOW || p >= c->memsz) return 0xffffffffu;
    char hostp[1024];
    win32_resolve_path((const char *)(c->mem + p), hostp, sizeof hostp);
    int flags = (access & 0x40000000u) ? O_RDWR : O_RDONLY;
    if (disp == 2) flags |= O_CREAT | O_TRUNC;
    else if (disp == 4) flags |= O_CREAT;
    int fd = open(hostp, flags, 0644);
    if (fd < 0) {
        g_last_err = (errno == ENOTDIR || errno == ENOENT) ? 3 : 2;
        return 0xffffffffu;
    }
    for (int i = 0; i < 128; ++i) {
        if (!g_files[i].used) { g_files[i].used = 1; g_files[i].fd = fd; return 0x200u + (uint32_t)i; }
    }
    close(fd);
    return 0xffffffffu;
}
static uint32_t api_ReadFile(Ctx *c) {
    uint32_t h = ARG(0), buf = ARG(1), n = ARG(2), outn = ARG(3);
    if (h < 0x200u || h >= 0x280u || !g_files[h - 0x200u].used || buf < LOW || buf + n > c->memsz) return 0;
    ssize_t r = read(g_files[h - 0x200u].fd, c->mem + buf, n);
    if (r < 0) return 0;
    if (outn >= LOW && outn + 4 <= c->memsz) st(c, outn, (uint32_t)r, 4);
    return 1;
}
static uint32_t api_WriteFile(Ctx *c) {
    uint32_t h = ARG(0), buf = ARG(1), n = ARG(2), outn = ARG(3);
    if (buf < LOW || buf + n > c->memsz) return 0;
    int fd = h == 0x11 ? 1 : (h == 0x12 ? 2 : (h >= 0x200u && h < 0x280u && g_files[h - 0x200u].used ? g_files[h - 0x200u].fd : -1));
    if (fd < 0) return 0;
    ssize_t w = write(fd, c->mem + buf, n);
    if (outn >= LOW && outn + 4 <= c->memsz) st(c, outn, w > 0 ? (uint32_t)w : 0u, 4);
    return w >= 0 ? 1u : 0u;
}
static uint32_t api_GetFileSize(Ctx *c) {
    uint32_t h = ARG(0), hi = ARG(1);
    if (h < 0x200u || h >= 0x280u || !g_files[h - 0x200u].used) return 0xffffffffu;
    struct stat sb;
    if (fstat(g_files[h - 0x200u].fd, &sb) != 0) return 0xffffffffu;
    if (hi >= LOW && hi + 4 <= c->memsz) st(c, hi, 0u, 4);
    return (uint32_t)sb.st_size;
}
static uint32_t api_SetFilePointer(Ctx *c) {
    uint32_t h = ARG(0), dist = ARG(1), method = ARG(3);
    if (h < 0x200u || h >= 0x280u || !g_files[h - 0x200u].used) return 0xffffffffu;
    int whence = method == 1 ? SEEK_CUR : (method == 2 ? SEEK_END : SEEK_SET);
    off_t r = lseek(g_files[h - 0x200u].fd, (int32_t)dist, whence);
    return r < 0 ? 0xffffffffu : (uint32_t)r;
}
static uint32_t api_CloseHandle(Ctx *c) {
    uint32_t h = ARG(0);
    if (h >= 0x200u && h < 0x280u && g_files[h - 0x200u].used) {
        close(g_files[h - 0x200u].fd);
        g_files[h - 0x200u].used = 0;
    }
    return 1;
}
static uint32_t api_GetFullPathNameA(Ctx *c) {
    uint32_t src = ARG(0), cap = ARG(1), dst = ARG(2), fpart = ARG(3);
    if (src < LOW || src >= c->memsz) return 0;
    const char *s = (const char *)(c->mem + src);
    char buf[512];
    if (!win32_full_path(s, buf, sizeof buf)) return 0;
    size_t n = strlen(buf);
    if (cap == 0 || dst < LOW || dst + cap > c->memsz) return (uint32_t)(n + 1);
    if (n >= cap) n = cap - 1;
    memcpy(c->mem + dst, buf, n);
    c->mem[dst + n] = 0;
    if (fpart >= LOW && fpart + 4 <= c->memsz) {
        const char *sl = strrchr(buf, '\\');
        st(c, fpart, sl ? (dst + (uint32_t)(sl - buf + 1)) : dst, 4);
    }
    return (uint32_t)n;
}
static uint32_t api_GetCurrentDirectoryA(Ctx *c) {
    uint32_t cap = ARG(0), dst = ARG(1);
    const char *s = g_current_dir;
    size_t n = strlen(s);
    if (cap == 0) return (uint32_t)(n + 1);
    if (dst >= LOW && dst + cap <= c->memsz) {
        if (n >= cap) n = cap - 1;
        memcpy(c->mem + dst, s, n);
        c->mem[dst + n] = 0;
        return (uint32_t)n;
    }
    return 0;
}
static uint32_t api_GetDriveTypeA(Ctx *c) { (void)c; return 3; }
static uint32_t api_SetCurrentDirectoryA(Ctx *c) {
    uint32_t p = ARG(0);
    if (p < LOW || p >= c->memsz) return 0;
    return win32_set_current_directory(c, (const char *)(c->mem + p));
}
static uint32_t api_GetDiskFreeSpaceA(Ctx *c) {
    uint32_t spc = ARG(1), bps = ARG(2), fc = ARG(3), tc = ARG(4);
    if (spc >= LOW) st(c, spc, 8u, 4);
    if (bps >= LOW) st(c, bps, 512u, 4);
    if (fc  >= LOW) st(c, fc,  262144u, 4);
    if (tc  >= LOW) st(c, tc,  524288u, 4);
    return 1;
}
static uint32_t api_FindFirstFileA(Ctx *c) { (void)c; g_last_err = 2; return 0xffffffffu; }

const ApiDef k32_file_apis[] = {
    {"kernel32.dll", "GetStdHandle", 1, api_GetStdHandle},
    {"kernel32.dll", "SetStdHandle", 2, win32_noop1},
    {"kernel32.dll", "GetFileType", 1, api_GetFileType},
    {"kernel32.dll", "SetHandleCount", 1, api_SetHandleCount},
    {"kernel32.dll", "GetFileAttributesA", 1, api_GetFileAttributesA},
    {"kernel32.dll", "CreateFileA", 7, api_CreateFileA},
    {"kernel32.dll", "ReadFile", 5, api_ReadFile},
    {"kernel32.dll", "WriteFile", 5, api_WriteFile},
    {"kernel32.dll", "GetFileSize", 2, api_GetFileSize},
    {"kernel32.dll", "SetFilePointer", 4, api_SetFilePointer},
    {"kernel32.dll", "CloseHandle", 1, api_CloseHandle},
    {"kernel32.dll", "GetFullPathNameA", 4, api_GetFullPathNameA},
    {"kernel32.dll", "GetCurrentDirectoryA", 2, api_GetCurrentDirectoryA},
    {"kernel32.dll", "SetCurrentDirectoryA", 1, api_SetCurrentDirectoryA},
    {"kernel32.dll", "GetDriveTypeA", 1, api_GetDriveTypeA},
    {"kernel32.dll", "GetDiskFreeSpaceA", 5, api_GetDiskFreeSpaceA},
    {"kernel32.dll", "FindFirstFileA", 2, api_FindFirstFileA},
    {"kernel32.dll", "FindNextFileA", 2, win32_noop0},
    {"kernel32.dll", "FindClose", 1, win32_noop1},
};
const size_t k32_file_api_count = sizeof(k32_file_apis) / sizeof(k32_file_apis[0]);
