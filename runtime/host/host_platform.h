/* Host OS calls the runtime needs on Windows, behind plain C types.
 * Runtime files see guest Win32 types, so they never include <windows.h>;
 * host_win32.c does, and implements these. */
#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define FL_HOST_INVALID_HANDLE ((void*)(intptr_t)-1)

unsigned long fl_host_pid(void);
void fl_host_sleep_ms(unsigned ms);

/* Duplex named pipe (desktop IPC). Return nonzero on success. */
void* fl_host_pipe_open(const char* name);
int fl_host_pipe_write(void* h, const void* data, uint32_t size, uint32_t* done);
int fl_host_pipe_read(void* h, void* out, uint32_t size, uint32_t* done);
int fl_host_pipe_peek(void* h, void* buf, uint32_t size, uint32_t* got, uint32_t* avail);
void fl_host_close_handle(void* h);

/* The guest's zero-filled address space; NULL on failure. */
void* fl_host_map_guest(size_t size);
/* Zero a page-aligned range by giving its pages back; 0 if the caller must memset. */
int fl_host_zero_pages(void* p, size_t n);

/* Memory in 4 KiB pages: total physical, available, this process's peak working set. */
uint64_t fl_host_phys_pages(void);
uint64_t fl_host_avail_pages(void);
uint64_t fl_host_peak_rss_pages(void);

/* Volume holding path: total/free blocks and block size. Nonzero on success. */
int fl_host_disk_space(const char* path, uint64_t* blocks, uint64_t* avail, uint32_t* block_size);

/* FileBasicInformation: FILETIMEs (0 or ~0 = keep) and attributes (0 = keep; bit 0 read-only). */
int fl_host_set_basic_info(const char* path, uint64_t access_time, uint64_t write_time, uint32_t attrs);

/* Shared libraries (LoadLibrary). fl_host_dlerror describes the last failure. */
void* fl_host_dlopen(const char* path);
void* fl_host_dlsym(void* lib, const char* name);
const char* fl_host_dlerror(void);
/* Full path of the running executable's directory, UTF-8. */
const char* fl_host_exe_dir(void);

/* SHA-1 (BCrypt) and system randomness. Nonzero on success. */
void* fl_host_sha1_new(void);
int fl_host_sha1_update(void* h, const void* data, size_t n);
int fl_host_sha1_final(void* h, unsigned char out[20]);
void fl_host_sha1_free(void* h);
int fl_host_random(void* out, size_t n);

/* Login name in UTF-8, or NULL. */
const char* fl_host_user_name(void);

#ifdef __cplusplus
}
#endif
