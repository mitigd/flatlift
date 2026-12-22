/* Modular ntdll.dll host layer declarations for flatlift. */
#pragma once
#include "../win32/win32.h"

#define STATUS_SUCCESS              0x00000000u
#define STATUS_UNSUCCESSFUL         0xC0000001u
#define STATUS_NOT_IMPLEMENTED      0xC0000002u
#define STATUS_INVALID_PARAMETER    0xC000000Du
#define STATUS_NO_MEMORY            0xC0000017u
#define STATUS_OBJECT_NAME_NOT_FOUND 0xC0000034u

extern const ApiDef ntdll_mem_apis[];  extern const size_t ntdll_mem_api_count;
/* 64 KiB-aligned, zeroed, committed read/write pages (NtAllocateVirtualMemory). */
uint32_t nt_allocate_virtual(Ctx *c, uint32_t size);
void     nt_free_virtual(Ctx *c, uint32_t base);
extern const ApiDef ntdll_file_apis[]; extern const size_t ntdll_file_api_count;
extern const ApiDef ntdll_proc_apis[]; extern const size_t ntdll_proc_api_count;
extern const ApiDef ntdll_sync_apis[]; extern const size_t ntdll_sync_api_count;
enum { NT_OBJECT_EVENT = 1, NT_OBJECT_MUTEX, NT_OBJECT_SEMAPHORE, NT_OBJECT_PROCESS, NT_OBJECT_THREAD };
int nt_object_kind(uint32_t handle);
int nt_object_signaled(uint32_t handle, uint32_t thread);
int nt_object_consume(uint32_t handle, uint32_t thread);
int nt_object_signal(uint32_t handle);
int nt_sync_close(uint32_t handle);
int nt_registry_close(uint32_t handle); /* 1 if handle was a registry key */
extern const ApiDef ntdll_time_apis[]; extern const size_t ntdll_time_api_count;
extern const ApiDef ntdll_thread_apis[]; extern const size_t ntdll_thread_api_count;
extern const ApiDef ntdll_reg_apis[];  extern const size_t ntdll_reg_api_count;
extern const ApiDef ntdll_rtl_apis[];  extern const size_t ntdll_rtl_api_count;
extern const ApiDef ntdll_charset_apis[]; extern const size_t ntdll_charset_api_count;
extern const ApiDef ntdll_object_apis[]; extern const size_t ntdll_object_api_count;
extern const ApiDef ntdll_critical_apis[]; extern const size_t ntdll_critical_api_count;
extern const ApiDef ntdll_sysinfo_apis[]; extern const size_t ntdll_sysinfo_api_count;
extern const ApiDef ntdll_image_apis[]; extern const size_t ntdll_image_api_count;
extern const ApiDef ntdll_directory_apis[]; extern const size_t ntdll_directory_api_count;
extern const ApiDef ntdll_resource_apis[];
extern const size_t ntdll_resource_api_count;
int ntdll_file_fd(uint32_t handle);
const char *ntdll_file_host_path(uint32_t handle);
/* Allocated bytes of a stat'ed file; Windows' struct stat has no st_blocks. */
#ifdef _WIN32
#define NT_STAT_ALLOC(sb) (((uint64_t)(sb).st_size + 4095u) & ~(uint64_t)4095u)
#else
#define NT_STAT_ALLOC(sb) ((uint64_t)(sb).st_blocks * 512u)
#endif
int ntdll_file_iso_dir(uint32_t handle, char *path, size_t cap); /* 1 if a CD directory handle */
void ntdll_directory_close(uint32_t handle);
int ntdll_has_cdrom(void);

/* Drive D: from CD images (ntdll/cdrom/drive.cpp). Paths are inside the disc, e.g. "\\SETUP\\A.DLL". */
int      cd_image_mounted(void);
uint32_t cd_generation(void);           /* changes when the disc is swapped */
void     cd_request_next_disc(void);    /* any thread (Ctrl+Shift+D) */
int      cd_image_count(void);
int      cd_image_info(int index, char *path, size_t cap); /* 1 if currently inserted, 0 otherwise */
int      cd_add_image(const char *path); /* validate and append, stable index, -1 on failure */
int      cd_request_disc(int index);    /* queued at guest checkpoint, 0 for invalid index */
int      cd_swap_status(void);          /* 0 idle, 1 pending, 2 inserted, -1 failed */
void     cd_poll(Ctx *c);               /* guest thread: apply a requested swap */
int      cd_lookup(const char *path, uint32_t *extent, uint32_t *size, int *is_dir);
uint32_t cd_read(uint32_t extent, uint64_t offset, void *buf, uint32_t n);
int      cd_list(const char *path, void (*cb)(void *ctx, const char *name, uint32_t size, int is_dir), void *ctx);
const char *cd_label(void);
uint64_t cd_volume_bytes(void);
extern const ApiDef ntdll_version_apis[]; extern const size_t ntdll_version_api_count;
/* Write the selected Windows version into PEB.OSMajorVersion..OSPlatformId. */
void ntdll_init_peb_version(Ctx *c, uint32_t peb);
extern const ApiDef ntdll_stub_apis[]; extern const size_t ntdll_stub_api_count;
extern const ApiDef ntdll_bitmap_apis[]; extern const size_t ntdll_bitmap_api_count;
extern const ApiDef ntdll_wine_debug_apis[]; extern const size_t ntdll_wine_debug_api_count;
extern const ApiDef ntdll_slist_apis[]; extern const size_t ntdll_slist_api_count;
extern const ApiDef ntdll_except_apis[]; extern const size_t ntdll_except_api_count;
extern const ApiDef ntdll_printf_apis[]; extern const size_t ntdll_printf_api_count;

/* Load a Wine NLS binary table (e.g. "locale.nls", "c_1252.nls") into guest memory. */
uint32_t ntdll_load_nls_file(Ctx *c, const char *filename, uint32_t *out_size);
