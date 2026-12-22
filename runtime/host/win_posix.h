/* POSIX spellings the C runtime uses that MinGW lacks. Force-included into C
 * files on Windows (meson.build); no <windows.h> here. */
#pragma once
#ifdef _WIN32
#include <stdint.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <direct.h>
#include <io.h>
#include <fcntl.h>

#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif
#ifndef O_CLOEXEC
#define O_CLOEXEC 0
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

/* MinGW's mkdir takes no mode. */
#define mkdir(path, mode) _mkdir(path)

#ifdef __cplusplus
extern "C" {
#endif
/* host_win32.c */
int64_t fl_host_pread(int fd, void *buf, size_t n, int64_t off);
int64_t fl_host_pwrite(int fd, const void *buf, size_t n, int64_t off);
#ifdef __cplusplus
}
#endif
#define pread(fd, buf, n, off)  fl_host_pread((fd), (buf), (n), (int64_t)(off))
#define pwrite(fd, buf, n, off) fl_host_pwrite((fd), (buf), (n), (int64_t)(off))
#define fsync(fd) _commit(fd)
#define realpath(path, out) _fullpath((out), (path), 1024)
static inline int fl_setenv(const char *k, const char *v, int overwrite) {
    if (!overwrite && getenv(k)) return 0;
    return _putenv_s(k, v);
}
#define setenv fl_setenv
#define unsetenv(k) _putenv_s((k), "")
#endif
