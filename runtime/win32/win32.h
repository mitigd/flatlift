/* Shared Win32-on-Linux host definitions (per-DLL folders, split by subsystem). */
#pragma once
#include "rt.h"
#include <stddef.h>

#define TEB_ADDR    0x00010000u
#define PEB_ADDR    0x00011000u
#define STR_ADDR    0x00012000u
#define STACK_HI    0x00400000u
#define HEAP_LO     0x11000000u

#define ARG(n) ld(c, c->r[ESP] + 4u + 4u * (n), 4)

typedef uint32_t (*HostFn)(Ctx *c);
typedef struct {
    const char *dll;
    const char *name;
    int nargs; /* < 0 for cdecl */
    HostFn fn;
} ApiDef;

typedef struct {
    const ApiDef *apis;
    size_t count;
} ApiTable;

extern uint32_t g_image_base;
extern uint32_t g_cmdline_va;
extern uint32_t g_cmdlinew_va;
extern uint32_t g_env_va;
extern uint32_t g_envw_va;
extern uint32_t g_exepath_va;
extern uint32_t g_last_err;
extern char     g_game_dir[512];
extern char     g_current_dir[512];
const char *win32_cd_root(void);

extern const uint32_t rn_image_entry;
extern const uint32_t rn_image_count;
extern const RnImage  rn_images[];
extern const uint32_t rn_init_count;
extern const uint32_t rn_init_order[];
extern const uint32_t rn_import_count;
extern const RnImport rn_imports[];

uint32_t win32_guest_alloc(Ctx *c, uint32_t sz);
uint32_t win32_guest_alloc_size(Ctx *c, uint32_t p);
int win32_guest_alloc_overlaps(uint32_t lo, uint32_t hi);
uint32_t win32_host_addr_of(const char *dll, const char *name);
int win32_has_host_api(const char *dll);
int win32_has_host_api_name(const char *dll, const char *name);
typedef uint32_t (*HostInvoke)(Ctx *c, void *opaque);
uint32_t win32_bind_host(const char *dll, const char *name, int nargs, HostInvoke invoke, void *opaque);
uint32_t win32_invoke_guest(Ctx *c, uint32_t target, const uint32_t *args, size_t count);
int win32_in_guest_callback(void);
/* Nonzero if rn_call can dispatch address: a lifted entry or a bound host stub. */
int win32_is_code(uint32_t address);
uint32_t win32_guest_export(Ctx *c, const char *dll, const char *name);
uint32_t win32_image_export_at(Ctx *c, uint32_t base, const char *name, int *is_image);
/* Index into rn_images of the loaded image containing address; -1 if none. */
int      win32_image_at(uint32_t address);
/* Named or #ordinal export of the image based at base; follows PE forwarders,
 * returns 0 if unresolved. */
uint32_t win32_image_export(Ctx *c, uint32_t base, const char *name);
int      win32_resolve_path(const char *gpath, char *out, size_t outsz);
int      win32_full_path(const char *path, char *out, size_t capacity);
int      win32_set_current_directory(Ctx *c, const char *path);

uint32_t win32_noop0(Ctx *c);
uint32_t win32_noop1(Ctx *c);
uint32_t win32_tick_ms(Ctx *c);
void win32_boot_guest(Ctx *c);
int win32_host_run(Ctx *c, const char *exe_path);

/* Subsystem API tables */
extern const ApiDef k32_mem_apis[];    extern const size_t k32_mem_api_count;
extern const ApiDef k32_file_apis[];   extern const size_t k32_file_api_count;
extern const ApiDef k32_proc_apis[];   extern const size_t k32_proc_api_count;
extern const ApiDef k32_str_apis[];    extern const size_t k32_str_api_count;
extern const ApiDef k32_time_apis[];   extern const size_t k32_time_api_count;
/* Graphics DLLs (generated Exports.cpp in each folder). */
extern const ApiDef user32_apis[];     extern const size_t user32_api_count;
extern const ApiDef user32_dpi_apis[]; extern const size_t user32_dpi_api_count;
extern const ApiDef gdi32_apis[];      extern const size_t gdi32_api_count;
extern const ApiDef ddraw_apis[];      extern const size_t ddraw_api_count;
extern const ApiDef d3d9_apis[];       extern const size_t d3d9_api_count;
extern const ApiDef ole32_com_apis[];  extern const size_t ole32_com_api_count;
extern const ApiDef advapi32_reg_apis[]; extern const size_t advapi32_reg_api_count;
extern const ApiDef advapi32_user_apis[]; extern const size_t advapi32_user_api_count;
extern const ApiDef advapi32_crypt_apis[]; extern const size_t advapi32_crypt_api_count;
extern const ApiDef winmm_timer_apis[]; extern const size_t winmm_timer_api_count;
extern const ApiDef fl_audio_apis[];    extern const size_t fl_audio_api_count;
extern const ApiDef fl_mmdev_apis[];    extern const size_t fl_mmdev_api_count;
