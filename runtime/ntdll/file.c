/* ntdll/file.c: real NtCreateFile, NtOpenFile, NtReadFile, NtWriteFile, NtQuery/SetInformationFile, NtClose. */
#define _GNU_SOURCE
#include "ntdll.h"
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include "host/host_platform.h"
#else
#include <sys/statvfs.h>
#endif
#include <unistd.h>

/* A handle is a host fd, or (iso) a file or directory on the CD image in drive D:. */
typedef struct {
    int used; int fd; int cdrom;
    int iso, is_dir;
    uint32_t extent, size, gen;
    uint64_t pos;
    char iso_path[512];
    int delete_on_close;   /* FILE_DELETE_ON_CLOSE, or FileDispositionInformation */
    char host_path[1024];  /* for deleting at close */
} NtFile;
static NtFile g_nt_files[128];
int ntdll_file_fd(uint32_t handle) {
    return handle >= 0x300 && handle < 0x380 && g_nt_files[handle - 0x300].used ? g_nt_files[handle - 0x300].fd : -1;
}
const char *ntdll_file_host_path(uint32_t handle) {
    return handle >= 0x300 && handle < 0x380 && g_nt_files[handle - 0x300].used ? g_nt_files[handle - 0x300].host_path : NULL;
}
#ifdef _WIN32
/* Windows can't open a directory as an fd: directory handles hold a NUL fd
 * and are described by their path. */
static int nt_fstat(int fd, struct stat *sb) {
    for (int i = 0; i < 128; ++i)
        if (g_nt_files[i].used && g_nt_files[i].fd == fd && g_nt_files[i].is_dir && !g_nt_files[i].iso)
            return stat(g_nt_files[i].host_path, sb);
    return fstat(fd, sb);
}
#define fstat(fd, sb) nt_fstat((fd), (sb))
#endif
static NtFile *iso_file(uint32_t h) {
    return h >= 0x300u && h < 0x380u && g_nt_files[h - 0x300u].used && g_nt_files[h - 0x300u].iso
               ? &g_nt_files[h - 0x300u] : NULL;
}
/* For directory.c: 1 and the in-disc path for a CD directory handle, -1 if its disc is gone. */
int ntdll_file_iso_dir(uint32_t h, char *path, size_t cap) {
    NtFile *f = iso_file(h);
    if (!f || !f->is_dir) return 0;
    if (f->gen != cd_generation()) return -1; /* opened on a disc that has been swapped out */
    snprintf(path, cap, "%s", f->iso_path);
    return 1;
}

#define STATUS_FILE_INVALID            0xC0000098u /* the disc was changed under this handle */
#define STATUS_ACCESS_DENIED_CD        0xC0000022u /* CDFS refuses every write */
#define STATUS_FILE_IS_A_DIRECTORY     0xC00000BAu
#define STATUS_NOT_A_DIRECTORY         0xC0000103u
#define STATUS_INVALID_DEVICE_REQUEST  0xC0000010u
#define FILE_DIRECTORY_FILE            0x00000001u
#define FILE_NON_DIRECTORY_FILE        0x00000040u
#define WRITE_ACCESS_MASK              0x40000116u /* GENERIC_WRITE|FILE_WRITE_DATA|APPEND|EA|ATTRIBUTES */
#define FILE_DELETE_ON_CLOSE           0x00001000u
#define STATUS_OBJECT_NAME_COLLISION   0xC0000035u
#define STATUS_OBJECT_PATH_NOT_FOUND   0xC000003Au
#define STATUS_ACCESS_DENIED           0xC0000022u
#define STATUS_DISK_FULL               0xC000007Fu
#define STATUS_CANNOT_DELETE           0xC0000121u
#define STATUS_DIRECTORY_NOT_EMPTY     0xC0000101u

static uint32_t status_from_errno(int e) {
    switch (e) {
    case ENOENT: return STATUS_OBJECT_NAME_NOT_FOUND;
    case ENOTDIR: return STATUS_OBJECT_PATH_NOT_FOUND;
    case EEXIST: return STATUS_OBJECT_NAME_COLLISION;
    case EACCES: case EPERM: case EROFS: return STATUS_ACCESS_DENIED;
    case EISDIR: return STATUS_FILE_IS_A_DIRECTORY;
    case ENOSPC: case EFBIG: return STATUS_DISK_FULL;
    case ENOTEMPTY: return STATUS_DIRECTORY_NOT_EMPTY;
    default: return STATUS_UNSUCCESSFUL;
    }
}

typedef struct { int used; int fd; uint64_t size; uint32_t protect; uint32_t alloc_attrs;
                 int iso; uint32_t extent; } NtSection;
static NtSection g_nt_sections[64];
#define SECTION_BASE 0x400u
#define SECTION_END  0x440u
static NtSection *section_for(uint32_t h) {
    return (h >= SECTION_BASE && h < SECTION_END && g_nt_sections[h - SECTION_BASE].used)
               ? &g_nt_sections[h - SECTION_BASE] : NULL;
}

/* If oa names something on D: while a CD image is in the drive, put the in-disc path in out. */
static int nt_oa_iso_path(Ctx *c, uint32_t oa, char *out, size_t outsz) {
    if (oa < LOW || oa + 16 > c->memsz) return 0;
    uint32_t us = ld(c, oa + 8, 4);
    if (us < LOW || us + 8 > c->memsz) return 0;
    uint16_t len = (uint16_t)(ld(c, us + 0, 2) / 2);
    uint32_t buf = ld(c, us + 4, 4);
    if (buf < LOW || buf + (uint32_t)len * 2 > c->memsz) return 0;
    char tmp[512];
    size_t n = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    for (size_t i = 0; i < n; ++i) {
        uint16_t ch = (uint16_t)ld(c, buf + (uint32_t)(i * 2), 2);
        tmp[i] = (char)(ch < 128 ? ch : '?');
    }
    tmp[n] = 0;
    const char *p = tmp;
    if (!strncmp(p, "\\??\\", 4)) p += 4;
    if (!((p[0] == 'D' || p[0] == 'd') && p[1] == ':') || !cd_image_mounted()) return 0;
    char full[512];
    if (!win32_full_path(p, full, sizeof full)) return 0;
    snprintf(out, outsz, "%s", full + 2);
    return 1;
}

static int nt_oa_to_path(Ctx *c, uint32_t oa, char *out, size_t outsz, int *cdrom) {
    if (oa < LOW || oa + 16 > c->memsz) return 0;
    uint32_t us = ld(c, oa + 8, 4); /* OBJECT_ATTRIBUTES.ObjectName */
    if (us < LOW || us + 8 > c->memsz) return 0;
    uint16_t len = (uint16_t)(ld(c, us + 0, 2) / 2);
    uint32_t buf = ld(c, us + 4, 4);
    if (buf < LOW || buf + (uint32_t)len * 2 > c->memsz) return 0;
    char tmp[512];
    size_t n = len < sizeof(tmp) - 1 ? len : sizeof(tmp) - 1;
    for (size_t i = 0; i < n; ++i) {
        uint16_t ch = (uint16_t)ld(c, buf + (uint32_t)(i * 2), 2);
        tmp[i] = (char)(ch < 128 ? ch : '?');
    }
    tmp[n] = 0;
    const char *p = tmp;
    if (!strncmp(p, "\\??\\", 4)) p += 4;
    if (cdrom) *cdrom = (p[0] == 'D' || p[0] == 'd') && p[1] == ':' && ntdll_has_cdrom();
    win32_resolve_path(p, out, outsz);
    return 1;
}

extern int nt_security_close(uint32_t handle);
static uint32_t api_NtClose(Ctx *c) {
    (void)c;
    uint32_t h = ARG(0);
    if (nt_sync_close(h)) return STATUS_SUCCESS;
    if (nt_registry_close(h)) return STATUS_SUCCESS;
    if (nt_security_close(h)) return STATUS_SUCCESS;
    NtSection *sec = section_for(h);
    if (sec) {
        if (sec->fd >= 0) close(sec->fd);
        memset(sec, 0, sizeof *sec);
        sec->fd = -1;
        return STATUS_SUCCESS;
    }
    if (h >= 0x300u && h < 0x380u && g_nt_files[h - 0x300u].used) {
        NtFile *f = &g_nt_files[h - 0x300u];
        ntdll_directory_close(h);
        if (f->fd >= 0) close(f->fd);
        if (f->delete_on_close && f->host_path[0]) {
            /* NT deletes when the last handle closes; flatlift handles are not duplicated. */
            if (f->is_dir ? rmdir(f->host_path) : unlink(f->host_path))
                fprintf(stderr, "flatlift: delete on close of %s failed: %s\n", f->host_path, strerror(errno));
        }
        memset(f, 0, sizeof *f);
        f->fd = -1;
    }
    return STATUS_SUCCESS;
}

/* Open a file or directory on the CD image. disp is the NT create disposition (FILE_OPEN = 1). */
static uint32_t iso_open(Ctx *c, uint32_t h_out, uint32_t iosb, uint32_t access, uint32_t disp, uint32_t options, const char *path) {
    uint32_t extent, size; int is_dir;
    if (!cd_lookup(path, &extent, &size, &is_dir)) {
        if (getenv("FL_FILE_TRACE")) fprintf(stderr, "[file] D:%s (CD) -> not found\n", path);
        return disp == 1u ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_ACCESS_DENIED_CD;
    }
    if ((access & WRITE_ACCESS_MASK) || (disp != 1u && disp != 3u)) return STATUS_ACCESS_DENIED_CD;
    if ((options & FILE_DIRECTORY_FILE) && !is_dir) return STATUS_NOT_A_DIRECTORY;
    if ((options & FILE_NON_DIRECTORY_FILE) && is_dir) return STATUS_FILE_IS_A_DIRECTORY;
    for (int i = 0; i < 128; ++i) {
        NtFile *f = &g_nt_files[i];
        if (f->used) continue;
        memset(f, 0, sizeof *f);
        f->used = 1; f->fd = -1; f->cdrom = 1; f->iso = 1; f->is_dir = is_dir;
        f->extent = extent; f->size = size; f->gen = cd_generation();
        snprintf(f->iso_path, sizeof f->iso_path, "%s", path);
        if (getenv("FL_FILE_TRACE")) fprintf(stderr, "[file] D:%s (CD) -> size=%u%s\n", path, size, is_dir ? " dir" : "");
        if (h_out >= LOW && h_out + 4 <= c->memsz) st(c, h_out, 0x300u + (uint32_t)i, 4);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 1u, 4); }
        return STATUS_SUCCESS;
    }
    return STATUS_NO_MEMORY;
}

/* Open a host file for NtCreateFile/NtOpenFile with NT dispositions:
 * 0 SUPERSEDE, 1 OPEN, 2 CREATE, 3 OPEN_IF, 4 OVERWRITE, 5 OVERWRITE_IF. The IO status
 * block's Information says what happened (FILE_SUPERSEDED 0, OPENED 1, CREATED 2,
 * OVERWRITTEN 3); kernelbase turns it into ERROR_ALREADY_EXISTS. */
static uint32_t host_open_checked(Ctx *c, uint32_t h_out, uint32_t iosb, uint32_t access, uint32_t disp,
                                  uint32_t options, const char *hostp, int cdrom);
static uint32_t host_open(Ctx *c, uint32_t h_out, uint32_t iosb, uint32_t access, uint32_t disp,
                          uint32_t options, const char *hostp, int cdrom) {
    uint32_t st_ = host_open_checked(c, h_out, iosb, access, disp, options, hostp, cdrom);
    if (st_ != STATUS_SUCCESS && getenv("FL_FILE_TRACE"))
        fprintf(stderr, "[file] open(\"%s\", disp=%u) -> status 0x%08x\n", hostp, disp, st_);
    return st_;
}
static uint32_t host_open_checked(Ctx *c, uint32_t h_out, uint32_t iosb, uint32_t access, uint32_t disp,
                                  uint32_t options, const char *hostp, int cdrom) {
    if (disp > 5) return STATUS_INVALID_PARAMETER;
    if (cdrom && ((access & WRITE_ACCESS_MASK) || disp != 1)) return STATUS_ACCESS_DENIED;
    struct stat sb;
    const int exists = stat(hostp, &sb) == 0;
    const int is_dir = exists && S_ISDIR(sb.st_mode);
    if (exists && disp == 2) return STATUS_OBJECT_NAME_COLLISION;
    if ((options & FILE_DIRECTORY_FILE) && exists && !is_dir) return STATUS_NOT_A_DIRECTORY;
    if ((options & FILE_NON_DIRECTORY_FILE) && is_dir) return STATUS_FILE_IS_A_DIRECTORY;
    /* Check that the parent directory exists (and is a directory).  A missing
     * intermediate component is a path error, never an invitation to create a
     * file at the truncated prefix. */
    int parent_ok = 1;
    char parent[1024];
    snprintf(parent, sizeof parent, "%s", hostp);
    char *slash = strrchr(parent, '/');
    if (slash) {
        if (slash == parent) slash[1] = 0; else *slash = 0;
        struct stat psb;
        if (stat(parent, &psb) != 0 || !S_ISDIR(psb.st_mode)) parent_ok = 0;
    }
    if (!exists && (disp == 1 || disp == 4))
        return parent_ok ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_PATH_NOT_FOUND;
    if (!exists && (disp != 1 && disp != 4) && !parent_ok) return STATUS_OBJECT_PATH_NOT_FOUND;
    int flags = (access & WRITE_ACCESS_MASK) && !is_dir ? O_RDWR : O_RDONLY;
    if (!exists && disp != 1 && disp != 4) flags |= O_CREAT | O_EXCL;
    if (exists && (disp == 0 || disp == 4 || disp == 5) && !is_dir) flags |= O_TRUNC;
    int fd = -1;
#ifdef _WIN32
    if (is_dir) {
        fd = open("NUL", O_RDONLY);
    } else if (!exists && (options & FILE_DIRECTORY_FILE)) {
        if (mkdir(hostp, 0755) == 0) fd = open("NUL", O_RDONLY);
    } else
#else
    if (!exists && (options & FILE_DIRECTORY_FILE)) {
        if (mkdir(hostp, 0755) == 0) fd = open(hostp, O_RDONLY | O_DIRECTORY);
    } else
#endif
    {
        fd = open(hostp, flags, 0644);
    }
    if (getenv("FL_FILE_TRACE")) fprintf(stderr, "[file] open(\"%s\", disp=%u) -> fd=%d\n", hostp, disp, fd);
    if (fd < 0) return status_from_errno(errno);
    uint32_t info = !exists ? 2u : disp == 0 ? 0u : (disp == 4 || disp == 5) ? 3u : 1u;
    for (int i = 0; i < 128; ++i) {
        NtFile *f = &g_nt_files[i];
        if (f->used) continue;
        memset(f, 0, sizeof *f);
        f->used = 1; f->fd = fd; f->cdrom = cdrom;
        f->is_dir = is_dir || (!exists && (options & FILE_DIRECTORY_FILE));
        f->delete_on_close = (options & FILE_DELETE_ON_CLOSE) != 0;
        snprintf(f->host_path, sizeof f->host_path, "%s", hostp);
        if (h_out >= LOW && h_out + 4 <= c->memsz) st(c, h_out, 0x300u + (uint32_t)i, 4);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, info, 4); }
        return STATUS_SUCCESS;
    }
    close(fd);
    return STATUS_NO_MEMORY;
}

static uint32_t api_NtCreateFile(Ctx *c) {
    uint32_t h_out = ARG(0), access = ARG(1), oa = ARG(2), iosb = ARG(3), disp = ARG(7), options = ARG(8);
    char hostp[1024];
    int cdrom = 0;
    if (nt_oa_iso_path(c, oa, hostp, sizeof hostp)) return iso_open(c, h_out, iosb, access, disp, options, hostp);
    if (!nt_oa_to_path(c, oa, hostp, sizeof hostp, &cdrom)) return STATUS_INVALID_PARAMETER;
    return host_open(c, h_out, iosb, access, disp, options, hostp, cdrom);
}

static uint32_t api_NtOpenFile(Ctx *c) {
    uint32_t h_out = ARG(0), access = ARG(1), oa = ARG(2), iosb = ARG(3), options = ARG(5);
    char hostp[1024];
    int cdrom = 0;
    if (nt_oa_iso_path(c, oa, hostp, sizeof hostp)) return iso_open(c, h_out, iosb, access, 1u, options, hostp);
    if (!nt_oa_to_path(c, oa, hostp, sizeof hostp, &cdrom)) return STATUS_INVALID_PARAMETER;
    return host_open(c, h_out, iosb, access, 1u, options, hostp, cdrom);
}

extern uint32_t nt_queue_io_apc(Ctx *c, uint32_t routine, uint32_t context, uint32_t iosb);
static uint32_t complete_read(Ctx *c, uint32_t status, uint32_t bytes) {
    uint32_t iosb = ARG(4);
    if (iosb >= LOW && iosb <= c->memsz - 8) {
        st(c, iosb, status, 4); st(c, iosb + 4, bytes, 4);
    }
    if (ARG(1)) nt_object_signal(ARG(1) & ~1u);
    if (ARG(2)) {
        uint32_t queued = nt_queue_io_apc(c, ARG(2), ARG(3), iosb);
        return queued ? queued : 0x103u; /* STATUS_PENDING: completion APC queued */
    }
    return status;
}
static uint32_t api_NtReadFile(Ctx *c) {
    uint32_t h = ARG(0), iosb = ARG(4), buf = ARG(5), len = ARG(6), offp = ARG(7);
    if (h < 0x300u || h >= 0x380u || !g_nt_files[h - 0x300u].used ||
        buf < LOW || buf > c->memsz || len > c->memsz - buf)
        return STATUS_INVALID_PARAMETER;
    if (ARG(2) && (iosb < LOW || iosb > c->memsz - 8)) return STATUS_INVALID_PARAMETER;
    NtFile *f = iso_file(h);
    if (f) {
        if (f->gen != cd_generation()) return STATUS_FILE_INVALID;
        if (f->is_dir) return STATUS_INVALID_DEVICE_REQUEST;
        if (offp >= LOW && offp + 8 <= c->memsz) {
            int64_t off = (int64_t)ld64(c, offp);
            if (off >= 0) f->pos = (uint64_t)off;
        }
        uint32_t want = f->pos >= f->size ? 0u : (uint32_t)(f->size - f->pos < len ? f->size - f->pos : len);
        uint32_t got = want ? cd_read(f->extent, f->pos, c->mem + buf, want) : 0u;
        f->pos += got;
        uint32_t stv = (got == 0 && len > 0) ? 0xC0000011u /* STATUS_END_OF_FILE */ : STATUS_SUCCESS;
        return complete_read(c, stv, got);
    }
    int fd = g_nt_files[h - 0x300u].fd;
    if (offp >= LOW && offp + 8 <= c->memsz) {
        int64_t off = (int64_t)ld64(c, offp);
        if (off >= 0 && lseek(fd, off, SEEK_SET) < 0) return status_from_errno(errno);
    }
    ssize_t r = read(fd, c->mem + buf, len);
    if (r < 0) return STATUS_UNSUCCESSFUL;
    uint32_t stv = (r == 0 && len > 0) ? 0xC0000011u /* STATUS_END_OF_FILE */ : STATUS_SUCCESS;
    return complete_read(c, stv, (uint32_t)r);
}

static uint32_t api_NtWriteFile(Ctx *c) {
    uint32_t h = ARG(0), iosb = ARG(4), buf = ARG(5), len = ARG(6);
    if (buf < LOW || buf + len > c->memsz) return STATUS_INVALID_PARAMETER;
    if (iso_file(h)) return STATUS_ACCESS_DENIED_CD;
    int fd = (h == 0x11) ? 1 : ((h == 0x12) ? 2 : ((h >= 0x300u && h < 0x380u && g_nt_files[h - 0x300u].used) ? g_nt_files[h - 0x300u].fd : -1));
    if (fd < 0) return STATUS_NOT_IMPLEMENTED;
    ssize_t w = write(fd, c->mem + buf, len);
    if (iosb >= LOW && iosb + 8 <= c->memsz) {
        st(c, iosb + 0, w >= 0 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL, 4);
        st(c, iosb + 4, w > 0 ? (uint32_t)w : 0u, 4);
    }
    return w >= 0 ? STATUS_SUCCESS : STATUS_UNSUCCESSFUL;
}

static uint32_t api_NtQueryInformationFile(Ctx *c) {
    uint32_t h = ARG(0), iosb = ARG(1), info = ARG(2), len = ARG(3), cls = ARG(4);
    if (h < 0x300u || h >= 0x380u || !g_nt_files[h - 0x300u].used || info < LOW || info + len > c->memsz)
        return STATUS_INVALID_PARAMETER;
    NtFile *f = iso_file(h);
    if (f) {
        if (f->gen != cd_generation()) return STATUS_FILE_INVALID;
        uint32_t n = 0;
        if (cls == 4 && len >= 40) { /* FileBasicInformation: CD files are read-only */
            memset(c->mem + info, 0, 40);
            st(c, info + 32, f->is_dir ? 0x11u : 0x01u, 4);
            n = 40;
        } else if (cls == 5 && len >= 24) { /* FileStandardInformation */
            memset(c->mem + info, 0, 24);
            st64(c, info + 0, ((uint64_t)f->size + 2047u) & ~2047ull);
            st64(c, info + 8, f->is_dir ? 0u : f->size);
            st(c, info + 16, 1u, 4);
            c->mem[info + 21] = (uint8_t)f->is_dir;
            n = 24;
        } else if (cls == 14 && len >= 8) { /* FilePositionInformation */
            st64(c, info, f->pos);
            n = 8;
        } else {
            return STATUS_NOT_IMPLEMENTED;
        }
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, n, 4); }
        return STATUS_SUCCESS;
    }
    int fd = g_nt_files[h - 0x300u].fd;
    if (cls == 4 && len >= 40) { /* FileBasicInformation */
        struct stat sb;
        if (fstat(fd, &sb) != 0) return STATUS_UNSUCCESSFUL;
        memset(c->mem + info, 0, 40);
        uint64_t mtime = (uint64_t)(sb.st_mtime + 11644473600LL) * 10000000ULL;
        st64(c, info + 0, mtime);
        st64(c, info + 8, mtime);
        st64(c, info + 16, mtime);
        st64(c, info + 24, mtime);
        st(c, info + 32, (uint32_t)(S_ISDIR(sb.st_mode) ? 0x10u : 0x80u), 4);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 40u, 4); }
        return STATUS_SUCCESS;
    }
    if (cls == 5 && len >= 24) { /* FileStandardInformation */
        struct stat sb;
        if (fstat(fd, &sb) != 0) return STATUS_UNSUCCESSFUL;
        memset(c->mem + info, 0, 24);
        st64(c, info + 0, (uint64_t)sb.st_size);
        st64(c, info + 8, (uint64_t)sb.st_size);
        st(c, info + 16, 1u, 4);
        c->mem[info + 21] = S_ISDIR(sb.st_mode) ? 1 : 0;
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 24u, 4); }
        return STATUS_SUCCESS;
    }
    if (cls == 14 && len >= 8) { /* FilePositionInformation */
        off_t pos = lseek(fd, 0, SEEK_CUR);
        st64(c, info, pos >= 0 ? (uint64_t)pos : 0ull);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 8u, 4); }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_IMPLEMENTED;
}

static uint32_t api_NtSetInformationFile(Ctx *c) {
    uint32_t h = ARG(0), iosb = ARG(1), info = ARG(2), len = ARG(3), cls = ARG(4);
    if (h < 0x300u || h >= 0x380u || !g_nt_files[h - 0x300u].used || info < LOW || info + len > c->memsz)
        return STATUS_INVALID_PARAMETER;
    NtFile *f = iso_file(h);
    if (f) {
        if (f->gen != cd_generation()) return STATUS_FILE_INVALID;
        if (cls != 14 || len < 8) return STATUS_ACCESS_DENIED_CD; /* everything else changes the file */
        f->pos = ld64(c, info);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 8u, 4); }
        return STATUS_SUCCESS;
    }
    NtFile *hf = &g_nt_files[h - 0x300u];
    int fd = hf->fd;
    uint32_t used = 0;
    if (cls == 14 && len >= 8) {                 /* FilePositionInformation */
        if (lseek(fd, (off_t)ld64(c, info), SEEK_SET) < 0) return status_from_errno(errno);
        used = 8;
    } else if (cls == 20 && len >= 8) {          /* FileEndOfFileInformation: SetEndOfFile */
        if (ftruncate(fd, (off_t)ld64(c, info))) return status_from_errno(errno);
        used = 8;
    } else if (cls == 19 && len >= 8) {          /* FileAllocationInformation: shrinking truncates */
        struct stat sb;
        uint64_t want = ld64(c, info);
        if (fstat(fd, &sb)) return status_from_errno(errno);
        if (want < (uint64_t)sb.st_size && ftruncate(fd, (off_t)want)) return status_from_errno(errno);
        used = 8;
    } else if (cls == 13 && len >= 1) {          /* FileDispositionInformation: delete on close */
        hf->delete_on_close = c->mem[info] != 0;
        used = 0;
    } else if (cls == 4 && len >= 40) {          /* FileBasicInformation: times and read-only */
        uint64_t access_t = ld64(c, info + 8), write_t = ld64(c, info + 16);
#ifdef _WIN32
        /* FILETIMEs go to the host as they are; 0 or -1 leaves a time unchanged. */
        if (!fl_host_set_basic_info(hf->host_path, access_t, write_t, ld(c, info + 32, 4)))
            return STATUS_ACCESS_DENIED;
#else
        struct timespec ts[2];
        for (int k = 0; k < 2; ++k) {
            uint64_t t = k ? write_t : access_t;
            if (!t || t == ~0ull) { ts[k].tv_sec = 0; ts[k].tv_nsec = UTIME_OMIT; continue; }
            uint64_t unix100 = t - 116444736000000000ull;
            ts[k].tv_sec = (time_t)(unix100 / 10000000ull);
            ts[k].tv_nsec = (long)(unix100 % 10000000ull) * 100;
        }
        if (futimens(fd, ts)) return status_from_errno(errno);
        uint32_t attrs = ld(c, info + 32, 4);
        if (attrs) {
            struct stat sb;
            if (fstat(fd, &sb)) return status_from_errno(errno);
            mode_t mode = (attrs & 1u) ? (sb.st_mode & ~0222u) : (sb.st_mode | 0200u);
            if (fchmod(fd, mode & 07777u)) return status_from_errno(errno);
        }
#endif
        used = 0;
    } else {
        fprintf(stderr, "flatlift: NtSetInformationFile class %u is not implemented\n", cls);
        return STATUS_NOT_IMPLEMENTED;
    }
    if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, used, 4); }
    return STATUS_SUCCESS;
}

static uint32_t api_NtCreateSection(Ctx *c) {
    uint32_t h_out = ARG(0), protect = ARG(4), attrs = ARG(5), file_handle = ARG(6);
    uint32_t max_size_ptr = ARG(3);
    if (!h_out || h_out < LOW || h_out + 4 > c->memsz) return STATUS_INVALID_PARAMETER;

    int fd = -1, iso = 0;
    uint32_t iso_extent = 0;
    uint64_t file_size = 0;
    NtFile *f = iso_file(file_handle);
    if (f) {
        if (f->gen != cd_generation()) return STATUS_FILE_INVALID;
        if (f->is_dir) return STATUS_INVALID_PARAMETER;
        iso = 1; iso_extent = f->extent; file_size = f->size;
    } else if (file_handle != 0) {
        if (file_handle < 0x300u || file_handle >= 0x380u ||
            !g_nt_files[file_handle - 0x300u].used)
            return 0xc0000008u; /* STATUS_INVALID_HANDLE */
        int src = g_nt_files[file_handle - 0x300u].fd;
        struct stat sb;
        if (fstat(src, &sb) != 0) return STATUS_UNSUCCESSFUL;
        file_size = (uint64_t)sb.st_size;
        fd = dup(src);
        if (fd < 0) return 0xc000009au;
    }

    uint64_t size = file_size;
    if (max_size_ptr && max_size_ptr >= LOW && max_size_ptr + 8 <= c->memsz) {
        int64_t req = (int64_t)ld64(c, max_size_ptr);
        if (req > 0) size = (uint64_t)req;
    }
    if (fd < 0 && !iso && size == 0) return STATUS_INVALID_PARAMETER;
    if (size > 0x70000000ull) {
        if (fd >= 0) close(fd);
        return 0xc0000023u; /* STATUS_SECTION_TOO_BIG */
    }

    for (int i = 0; i < 64; ++i) {
        if (!g_nt_sections[i].used) {
            NtSection *sec = &g_nt_sections[i];
            sec->used = 1;
            sec->fd = fd;
            sec->size = size;
            sec->protect = protect;
            sec->alloc_attrs = attrs;
            sec->iso = iso;
            sec->extent = iso_extent;
            st(c, h_out, SECTION_BASE + (uint32_t)i, 4);
            if (getenv("FL_FILE_TRACE")) fprintf(stderr, "[file] NtCreateSection size=%llu protect=0x%x attrs=0x%x file=0x%x -> h=0x%x\n",
                (unsigned long long)size, protect, attrs, file_handle, SECTION_BASE + (uint32_t)i);
            return STATUS_SUCCESS;
        }
    }
    if (fd >= 0) close(fd);
    return STATUS_NO_MEMORY;
}

static uint32_t api_NtOpenSection(Ctx *c) {
    uint32_t h_out = ARG(0);
    if (!h_out || h_out < LOW || h_out + 4 > c->memsz) return STATUS_INVALID_PARAMETER;
    return STATUS_OBJECT_NAME_NOT_FOUND;
}

static uint32_t api_NtMapViewOfSection(Ctx *c) {
    uint32_t h = ARG(0);
    uint32_t base_ptr = ARG(2), offset_ptr = ARG(5), size_ptr = ARG(6);
    NtSection *sec = section_for(h);
    if (!sec) return 0xc0000008u; /* STATUS_INVALID_HANDLE */
    if (!base_ptr || base_ptr < LOW || base_ptr + 4 > c->memsz) return STATUS_INVALID_PARAMETER;

    uint64_t offset = 0;
    if (offset_ptr && offset_ptr >= LOW && offset_ptr + 8 <= c->memsz)
        offset = ld64(c, offset_ptr);
    if (offset > sec->size) return STATUS_INVALID_PARAMETER;

    uint64_t view_size = 0;
    if (size_ptr && size_ptr >= LOW && size_ptr + 4 <= c->memsz)
        view_size = ld(c, size_ptr, 4);
    if (view_size == 0) view_size = sec->size - offset;
    if (view_size > sec->size - offset) view_size = sec->size - offset;
    uint64_t mapped_size = (view_size + 0xfffu) & ~0xfffu;
    if (mapped_size < 0x1000) mapped_size = 0x1000;

    /* Bump-allocate page-aligned guest memory from the shared guest heap. */
    uint32_t raw = win32_guest_alloc(c, (uint32_t)mapped_size + 0x1000u);
    if (!raw) return STATUS_NO_MEMORY;
    uint32_t base = (raw + 0xfffu) & ~0xfffu;
    /* win32_guest_alloc reserved mapped_size + 0x1000, so alignment is in range. */
    memset(c->mem + base, 0, (size_t)mapped_size);

    if (sec->iso && view_size > 0) {
        if (cd_read(sec->extent, offset, c->mem + base, (uint32_t)view_size) != (uint32_t)view_size) return STATUS_UNSUCCESSFUL;
    } else if (sec->fd >= 0 && view_size > 0) {
        size_t want = (size_t)view_size;
        size_t done = 0;
        while (done < want) {
            ssize_t n = pread(sec->fd, c->mem + base + done, want - done,
                              (off_t)(offset + done));
            if (n < 0) {
                if (errno == EINTR) continue;
                return STATUS_UNSUCCESSFUL;
            }
            if (n == 0) break;
            done += (size_t)n;
        }
    }
    if (c->mem[base] == 0 && getenv("FL_FILE_TRACE")) { /* no-op silence */ }

    st(c, base_ptr, base, 4);
    if (size_ptr && size_ptr >= LOW && size_ptr + 4 <= c->memsz)
        st(c, size_ptr, (uint32_t)mapped_size, 4);
    if (getenv("FL_FILE_TRACE")) fprintf(stderr, "[file] NtMapViewOfSection h=0x%x off=%llu size=%llu -> base=0x%x\n",
        h, (unsigned long long)offset, (unsigned long long)view_size, base);
    return STATUS_SUCCESS;
}

static uint32_t api_NtUnmapViewOfSection(Ctx *c) {
    (void)c;
    return STATUS_SUCCESS;
}

static uint64_t nt_file_time(time_t seconds) {
    return ((uint64_t)seconds + 11644473600ull) * 10000000ull;
}
static uint32_t query_attributes(Ctx *c, int full) {
    uint32_t oa = ARG(0), info = ARG(1);
    uint32_t bytes = full ? 56u : 40u;
    if (info < LOW || info > c->memsz || bytes > c->memsz - info)
        return STATUS_INVALID_PARAMETER;
    char hostp[1024];
    if (nt_oa_iso_path(c, oa, hostp, sizeof hostp)) {
        uint32_t extent, size; int is_dir;
        if (!cd_lookup(hostp, &extent, &size, &is_dir)) return STATUS_OBJECT_NAME_NOT_FOUND;
        memset(c->mem + info, 0, bytes);
        if (full) {
            st64(c, info + 32, ((uint64_t)size + 2047u) & ~2047ull);
            st64(c, info + 40, is_dir ? 0u : size);
        }
        st(c, info + (full ? 48 : 32), is_dir ? 0x11u : 0x01u, 4);
        return STATUS_SUCCESS;
    }
    if (!nt_oa_to_path(c, oa, hostp, sizeof hostp, NULL)) return STATUS_OBJECT_NAME_NOT_FOUND;
    struct stat sb;
    if (stat(hostp, &sb) != 0) return status_from_errno(errno);
    memset(c->mem + info, 0, bytes);
    st64(c, info, nt_file_time(sb.st_ctime));
    st64(c, info + 8, nt_file_time(sb.st_atime));
    st64(c, info + 16, nt_file_time(sb.st_mtime));
    st64(c, info + 24, nt_file_time(sb.st_ctime));
    if (full) {
        st64(c, info + 32, NT_STAT_ALLOC(sb));
        st64(c, info + 40, S_ISDIR(sb.st_mode) ? 0ull : (uint64_t)sb.st_size);
    }
    st(c, info + (full ? 48 : 32), S_ISDIR(sb.st_mode) ? 0x10u : 0x80u, 4);
    return STATUS_SUCCESS;
}
static uint32_t api_NtQueryAttributesFile(Ctx *c) { return query_attributes(c, 0); }
static uint32_t api_NtQueryFullAttributesFile(Ctx *c) { return query_attributes(c, 1); }

static uint32_t api_NtQueryVolumeInformationFile(Ctx *c) {
    uint32_t h = ARG(0), iosb = ARG(1), info = ARG(2), len = ARG(3), cls = ARG(4);
    if (info < LOW || info + len > c->memsz) return STATUS_INVALID_PARAMETER;
    NtFile *file = h >= 0x300 && h < 0x380 && g_nt_files[h - 0x300].used ? &g_nt_files[h - 0x300] : NULL;
    if (cls == 4 && len >= 8) { /* FileFsDeviceInformation */
        uint32_t dev = (h == 0x10u || h == 0x11u || h == 0x12u) ? 0x0000001bu /* FILE_DEVICE_CONSOLE */
                         : (file && file->cdrom) ? 3u /* FILE_DEVICE_CD_ROM_FILE_SYSTEM */ : 8u /* FILE_DEVICE_DISK_FILE_SYSTEM */;
        st(c, info + 0, dev, 4);
        st(c, info + 4, 0u, 4);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, STATUS_SUCCESS, 4); st(c, iosb + 4, 8u, 4); }
        return STATUS_SUCCESS;
    }
    if (!file) return STATUS_INVALID_PARAMETER;
    if (cls == 5 && len >= 12) { /* FileFsAttributeInformation */
        const char *fs = file->cdrom ? "CDFS" : "NTFS";
        uint32_t bytes = (uint32_t)strlen(fs) * 2;
        if (len < 12 + bytes) return 0xc0000023u;
        st(c, info + 0, file->cdrom ? 0x00080000u /* FILE_READ_ONLY_VOLUME */ : 0x00000003u, 4);
        st(c, info + 4, 255u, 4); st(c, info + 8, bytes, 4);
        for (unsigned i = 0; i < bytes / 2; ++i) st(c, info + 12 + i * 2, (uint8_t)fs[i], 2);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, 0, 4); st(c, iosb + 4, 12 + bytes, 4); }
        return STATUS_SUCCESS;
    }
    if (file->iso) {
        if (file->gen != cd_generation()) return STATUS_FILE_INVALID;
        if (cls == 3 && len >= 24) { /* FileFsSizeInformation: a full disc of 2048-byte sectors */
            st64(c, info, cd_volume_bytes() / 2048u); st64(c, info + 8, 0);
            st(c, info + 16, 1, 4); st(c, info + 20, 2048, 4);
            if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, 0, 4); st(c, iosb + 4, 24, 4); }
            return STATUS_SUCCESS;
        }
        if (cls == 1 && len >= 18) { /* FileFsVolumeInformation: the disc's label */
            const char *label = getenv("FL_CD_LABEL");
            if (!label) label = cd_label();
            uint32_t bytes = (uint32_t)strlen(label) * 2, serial = 0x811c9dc5u;
            if (bytes > len - 18) return 0xc0000023u;
            for (const char *q = label; *q; ++q) serial = (serial ^ (uint8_t)*q) * 16777619u;
            memset(c->mem + info, 0, len);
            st(c, info + 8, serial, 4); st(c, info + 12, bytes, 4);
            for (unsigned i = 0; i < bytes / 2; ++i) st(c, info + 18 + i * 2, (uint8_t)label[i], 2);
            if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, 0, 4); st(c, iosb + 4, 18 + bytes, 4); }
            return STATUS_SUCCESS;
        }
        return STATUS_NOT_IMPLEMENTED;
    }
    if (cls == 3 && len >= 24) { /* FileFsSizeInformation */
#ifdef _WIN32
        uint64_t blocks, avail; uint32_t bsize;
        if (!fl_host_disk_space(file->host_path, &blocks, &avail, &bsize)) return STATUS_UNSUCCESSFUL;
        st64(c, info, blocks); st64(c, info + 8, avail);
        st(c, info + 16, bsize / 512, 4); st(c, info + 20, 512, 4);
#else
        struct statvfs fs;
        if (fstatvfs(file->fd, &fs)) return STATUS_UNSUCCESSFUL;
        st64(c, info, fs.f_blocks); st64(c, info + 8, fs.f_bavail);
        st(c, info + 16, fs.f_frsize / 512, 4); st(c, info + 20, 512, 4);
#endif
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, 0, 4); st(c, iosb + 4, 24, 4); }
        return STATUS_SUCCESS;
    }
    if (cls == 1 && len >= 18) { /* FileFsVolumeInformation */
        const char *label = file->cdrom ? getenv("FL_CD_LABEL") : NULL;
        if (!label) label = "FLATLIFT";
        uint32_t bytes = (uint32_t)strlen(label) * 2;
        if (bytes > len - 18) return 0xc0000023u;
        struct stat sb;
        if (fstat(file->fd, &sb)) return STATUS_UNSUCCESSFUL;
        memset(c->mem + info, 0, len);
        st(c, info + 8, (uint32_t)sb.st_dev, 4); st(c, info + 12, bytes, 4);
        for (unsigned i = 0; i < bytes / 2; ++i) st(c, info + 18 + i * 2, (uint8_t)label[i], 2);
        if (iosb >= LOW && iosb + 8 <= c->memsz) { st(c, iosb, 0, 4); st(c, iosb + 4, 18 + bytes, 4); }
        return STATUS_SUCCESS;
    }
    return STATUS_NOT_IMPLEMENTED;
}

const ApiDef ntdll_file_apis[] = {
    {"ntdll.dll", "NtClose", 1, api_NtClose},
    {"ntdll.dll", "NtCreateFile", 11, api_NtCreateFile},
    {"ntdll.dll", "NtOpenFile", 6, api_NtOpenFile},
    {"ntdll.dll", "NtReadFile", 9, api_NtReadFile},
    {"ntdll.dll", "NtWriteFile", 9, api_NtWriteFile},
    {"ntdll.dll", "NtQueryInformationFile", 5, api_NtQueryInformationFile},
    {"ntdll.dll", "NtSetInformationFile", 5, api_NtSetInformationFile},
    {"ntdll.dll", "NtQueryAttributesFile", 2, api_NtQueryAttributesFile},
    {"ntdll.dll", "NtQueryFullAttributesFile", 2, api_NtQueryFullAttributesFile},
    {"ntdll.dll", "NtQueryVolumeInformationFile", 5, api_NtQueryVolumeInformationFile},
    {"ntdll.dll", "NtCreateSection", 7, api_NtCreateSection},
    {"ntdll.dll", "NtOpenSection", 3, api_NtOpenSection},
    {"ntdll.dll", "NtMapViewOfSection", 10, api_NtMapViewOfSection},
    {"ntdll.dll", "NtUnmapViewOfSection", 2, api_NtUnmapViewOfSection},
};
const size_t ntdll_file_api_count = sizeof(ntdll_file_apis) / sizeof(ntdll_file_apis[0]);
