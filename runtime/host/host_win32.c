/* Windows implementation of host_platform.h. The only runtime file that
 * includes <windows.h>; keep guest headers out of it. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#define NOMINMAX
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include <psapi.h>
#include <bcrypt.h>
#include <stdio.h>
#include <io.h>
#include <fcntl.h>
#include "host_platform.h"

unsigned long fl_host_pid(void) { return GetCurrentProcessId(); }
void fl_host_sleep_ms(unsigned ms) { Sleep(ms); }

void* fl_host_pipe_open(const char* name) {
    HANDLE h = CreateFileA(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    return h == INVALID_HANDLE_VALUE ? FL_HOST_INVALID_HANDLE : (void*)h;
}
int fl_host_pipe_write(void* h, const void* data, uint32_t size, uint32_t* done) {
    DWORD n = 0;
    BOOL ok = WriteFile((HANDLE)h, data, size, &n, NULL);
    *done = n;
    return ok && n;
}
int fl_host_pipe_read(void* h, void* out, uint32_t size, uint32_t* done) {
    DWORD n = 0;
    BOOL ok = ReadFile((HANDLE)h, out, size, &n, NULL);
    *done = n;
    return ok && n;
}
int fl_host_pipe_peek(void* h, void* buf, uint32_t size, uint32_t* got, uint32_t* avail) {
    DWORD g = 0, a = 0;
    BOOL ok = PeekNamedPipe((HANDLE)h, buf, size, &g, &a, NULL);
    *got = g;
    *avail = a;
    return ok;
}
void fl_host_close_handle(void* h) { CloseHandle((HANDLE)h); }

uint64_t fl_host_phys_pages(void) {
    MEMORYSTATUSEX m = {0}; m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullTotalPhys / 4096 : 0;
}
uint64_t fl_host_avail_pages(void) {
    MEMORYSTATUSEX m = {0}; m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullAvailPhys / 4096 : 0;
}
uint64_t fl_host_peak_rss_pages(void) {
    PROCESS_MEMORY_COUNTERS pmc = {0}; pmc.cb = sizeof pmc;
    return GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc) ? pmc.PeakWorkingSetSize / 4096 : 0;
}

int fl_host_disk_space(const char* path, uint64_t* blocks, uint64_t* avail, uint32_t* block_size) {
    char full[MAX_PATH], root[MAX_PATH];
    if (!GetFullPathNameA(path, MAX_PATH, full, NULL) || !GetVolumePathNameA(full, root, MAX_PATH)) return 0;
    ULARGE_INTEGER freeToCaller, total, freeTotal;
    if (!GetDiskFreeSpaceExA(root, &freeToCaller, &total, &freeTotal)) return 0;
    *blocks = total.QuadPart / 4096;
    *avail = freeToCaller.QuadPart / 4096;
    *block_size = 4096;
    return 1;
}

const char* fl_host_user_name(void) {
    static char name[257 * 3];
    WCHAR wide[257];
    DWORD n = 257;
    if (!GetUserNameW(wide, &n)) return NULL;
    return WideCharToMultiByte(CP_UTF8, 0, wide, -1, name, sizeof name, NULL, NULL) ? name : NULL;
}

/* Positional I/O on a CRT fd; leaves the file pointer alone. */
int64_t fl_host_pread(int fd, void *buf, size_t n, int64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD got = 0;
    if (!ReadFile(h, buf, (DWORD)n, &got, &ov)) return GetLastError() == ERROR_HANDLE_EOF ? 0 : -1;
    return got;
}
int64_t fl_host_pwrite(int fd, const void *buf, size_t n, int64_t off) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    OVERLAPPED ov = {0};
    ov.Offset = (DWORD)off; ov.OffsetHigh = (DWORD)(off >> 32);
    DWORD put = 0;
    return WriteFile(h, buf, (DWORD)n, &put, &ov) ? (int64_t)put : -1;
}

/* Guest files are binary; MinGW's open() defaults to text mode. */
__attribute__((constructor)) static void fl_host_binary_mode(void) { _set_fmode(_O_BINARY); }

int fl_host_set_basic_info(const char* path, uint64_t access_time, uint64_t write_time, uint32_t attrs) {
    HANDLE h = CreateFileA(path, FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FILETIME a, w;
    a.dwLowDateTime = (DWORD)access_time; a.dwHighDateTime = (DWORD)(access_time >> 32);
    w.dwLowDateTime = (DWORD)write_time;  w.dwHighDateTime = (DWORD)(write_time >> 32);
    int keep_a = !access_time || access_time == ~0ull, keep_w = !write_time || write_time == ~0ull;
    BOOL ok = SetFileTime(h, NULL, keep_a ? NULL : &a, keep_w ? NULL : &w);
    CloseHandle(h);
    if (ok && attrs) {
        DWORD cur = GetFileAttributesA(path);
        if (cur == INVALID_FILE_ATTRIBUTES) return 0;
        cur = (attrs & 1u) ? (cur | FILE_ATTRIBUTE_READONLY) : (cur & ~FILE_ATTRIBUTE_READONLY);
        ok = SetFileAttributesA(path, cur);
    }
    return ok;
}

void* fl_host_map_guest(size_t size) {
    /* Committed pages are demand-zero: untouched ones take commit charge, not RAM. */
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
}
int fl_host_zero_pages(void* p, size_t n) {
    if (((uintptr_t)p | n) & 0xfff) return 0;
    return VirtualFree(p, n, MEM_DECOMMIT) && VirtualAlloc(p, n, MEM_COMMIT, PAGE_READWRITE) == p;
}

void* fl_host_dlopen(const char* path) { return (void*)LoadLibraryA(path); }
void* fl_host_dlsym(void* lib, const char* name) { return (void*)GetProcAddress((HMODULE)lib, name); }
const char* fl_host_dlerror(void) {
    static char text[64];
    snprintf(text, sizeof text, "Windows error %lu", GetLastError());
    return text;
}
const char* fl_host_exe_dir(void) {
    static char dir[MAX_PATH * 3];
    if (!dir[0]) {
        WCHAR wide[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL, wide, MAX_PATH);
        while (n && wide[n - 1] != L'\\' && wide[n - 1] != L'/') --n;
        if (n) wide[n - 1] = 0; else wcscpy(wide, L".");
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, dir, sizeof dir, NULL, NULL);
    }
    return dir;
}

void* fl_host_sha1_new(void) {
    static BCRYPT_ALG_HANDLE alg;
    static INIT_ONCE once = INIT_ONCE_STATIC_INIT;
    BOOL pending;
    if (InitOnceBeginInitialize(&once, 0, &pending, NULL) && pending) {
        if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA1_ALGORITHM, NULL, 0))) alg = NULL;
        InitOnceComplete(&once, 0, NULL);
    }
    BCRYPT_HASH_HANDLE h = NULL;
    return alg && BCRYPT_SUCCESS(BCryptCreateHash(alg, &h, NULL, 0, NULL, 0, 0)) ? (void*)h : NULL;
}
int fl_host_sha1_update(void* h, const void* data, size_t n) {
    return BCRYPT_SUCCESS(BCryptHashData((BCRYPT_HASH_HANDLE)h, (PUCHAR)data, (ULONG)n, 0));
}
int fl_host_sha1_final(void* h, unsigned char out[20]) {
    return BCRYPT_SUCCESS(BCryptFinishHash((BCRYPT_HASH_HANDLE)h, out, 20, 0));
}
void fl_host_sha1_free(void* h) { if (h) BCryptDestroyHash((BCRYPT_HASH_HANDLE)h); }
int fl_host_random(void* out, size_t n) {
    return BCRYPT_SUCCESS(BCryptGenRandom(NULL, (PUCHAR)out, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}
