/* Drive D: from CD images: NT file calls on an ISO9660 image, and a disc swap. */
#define _GNU_SOURCE
#include "ntdll/ntdll.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

char g_game_dir[512] = ".";
char g_current_dir[512] = "C:\\Game";
uint32_t g_last_err;
const char *win32_cd_root(void) { return NULL; }
uint32_t win32_noop0(Ctx *c) { (void)c; return 0; }
uint32_t win32_noop1(Ctx *c) { (void)c; return 1; }
uint32_t win32_invoke_guest(Ctx *c, uint32_t target, const uint32_t *args, size_t count) {
    (void)c; (void)target; (void)args; (void)count; assert(!"unexpected callback"); return 0;
}
uint32_t win32_guest_alloc(Ctx *c, uint32_t size) {
    static uint32_t next = 0x40000;
    uint32_t p = next;
    next += (size + 0xfff) & ~0xfffu;
    assert(next < c->memsz);
    return p;
}
static int changes[2];
void fl_user32_media_changed(Ctx *c, int arrival) { (void)c; ++changes[arrival ? 1 : 0]; }

static uint32_t call(Ctx *c, const char *name, unsigned n, ...) {
    const ApiTable tables[] = {
        {ntdll_file_apis, ntdll_file_api_count},
        {ntdll_directory_apis, ntdll_directory_api_count},
        {ntdll_object_apis, ntdll_object_api_count},
    };
    va_list args;
    va_start(args, n);
    for (unsigned i = 0; i < n; ++i) st(c, c->r[ESP] + 4 + i * 4, va_arg(args, unsigned), 4);
    va_end(args);
    for (unsigned t = 0; t < sizeof tables / sizeof tables[0]; ++t)
        for (size_t i = 0; i < tables[t].count; ++i)
            if (!strcmp(name, tables[t].apis[i].name)) return tables[t].apis[i].fn(c);
    assert(!"missing API"); return 0;
}

/* A minimal ISO9660 image: root { SUB/ { DEEP.DAT }, HELLO.TXT }, volume label `label`. */
static unsigned char iso[24 * 2048];
static void both16(unsigned char *p, uint16_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 8; p[3] = v; }
static void both32(unsigned char *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) { p[i] = (unsigned char)(v >> (8 * i)); p[7 - i] = (unsigned char)(v >> (8 * i)); }
}
static unsigned record(unsigned char *p, uint32_t extent, uint32_t size, int dir, const char *name, unsigned name_len) {
    unsigned len = 33 + name_len + !(name_len & 1);
    memset(p, 0, len);
    p[0] = (unsigned char)len; both32(p + 2, extent); both32(p + 10, size);
    p[25] = dir ? 2 : 0; both16(p + 28, 1); p[32] = (unsigned char)name_len;
    memcpy(p + 33, name, name_len);
    return len;
}
static void write_iso(const char *path, const char *label, const char *hello) {
    memset(iso, 0, sizeof iso);
    unsigned char *pvd = iso + 16 * 2048;
    pvd[0] = 1; memcpy(pvd + 1, "CD001", 5); pvd[6] = 1;
    memset(pvd + 40, ' ', 32); memcpy(pvd + 40, label, strlen(label));
    both32(pvd + 80, 24); both16(pvd + 120, 1); both16(pvd + 124, 1); both16(pvd + 128, 2048);
    record(pvd + 156, 18, 2048, 1, "\0", 1);
    unsigned char *term = iso + 17 * 2048;
    term[0] = 0xff; memcpy(term + 1, "CD001", 5); term[6] = 1;
    unsigned char *root = iso + 18 * 2048, *sub = iso + 19 * 2048;
    unsigned o = record(root, 18, 2048, 1, "\0", 1);
    o += record(root + o, 18, 2048, 1, "\1", 1);
    o += record(root + o, 20, (uint32_t)strlen(hello), 0, "HELLO.TXT;1", 11);
    record(root + o, 19, 2048, 1, "SUB", 3);
    o = record(sub, 19, 2048, 1, "\0", 1);
    o += record(sub + o, 18, 2048, 1, "\1", 1);
    record(sub + o, 21, 3000, 0, "DEEP.DAT;1", 10);
    memcpy(iso + 20 * 2048, hello, strlen(hello));
    for (unsigned i = 0; i < 3000; ++i) iso[21 * 2048 + i] = (unsigned char)(i * 7);
    FILE *f = fopen(path, "wb"); assert(f);
    assert(fwrite(iso, 1, sizeof iso, f) == sizeof iso); assert(!fclose(f));
}

static void set_name(Ctx *c, const char *path) {
    st(c, 0x15100, 24, 4); st(c, 0x15108, 0x15200, 4);
    st(c, 0x15200, (uint32_t)strlen(path) * 2, 2); st(c, 0x15204, 0x15300, 4);
    for (size_t i = 0; i < strlen(path); ++i) st(c, 0x15300 + (uint32_t)i * 2, (unsigned char)path[i], 2);
}
static uint32_t open_file(Ctx *c, const char *path, uint32_t access, uint32_t options, uint32_t *status) {
    set_name(c, path);
    *status = call(c, "NtOpenFile", 6, 0x15000u, access, 0x15100u, 0x15010u, 1u, options);
    return ld(c, 0x15000, 4);
}
static void set_mask(Ctx *c, const char *mask) {
    st(c, 0x15400, (uint32_t)strlen(mask) * 2, 2); st(c, 0x15404, 0x15500, 4);
    for (size_t i = 0; i < strlen(mask); ++i) st(c, 0x15500 + (uint32_t)i * 2, (unsigned char)mask[i], 2);
}
static int has_name(Ctx *c, uint32_t rec, const char *name) {
    if (ld(c, rec + 60, 4) != strlen(name) * 2) return 0;
    for (size_t i = 0; i < strlen(name); ++i) if (ld(c, rec + 94 + (uint32_t)i * 2, 2) != (unsigned char)name[i]) return 0;
    return 1;
}

int main(void) {
    Ctx c = {0}; c.memsz = 1 << 22; c.mem = calloc(1, c.memsz); c.r[ESP] = LOW;
    assert(c.mem);
    char dir[] = "/tmp/flatlift-iso-XXXXXX", one[600], two[600], images[1300];
    assert(mkdtemp(dir));
    snprintf(one, sizeof one, "%s/disc1.iso", dir); write_iso(one, "DISC_ONE", "hello one");
    snprintf(two, sizeof two, "%s/disc2.iso", dir); write_iso(two, "DISC_TWO", "second disc!");
    snprintf(images, sizeof images, "%s;%s", one, two);
    assert(!setenv("FL_CD_IMAGES", images, 1));
    assert(ntdll_has_cdrom() && cd_image_mounted());

    /* Case-insensitive lookup, sequential and positioned reads, standard information. */
    uint32_t st_ = 0;
    uint32_t h = open_file(&c, "D:\\sub\\Deep.dat", 0x80100000u, 0x40u, &st_);
    assert(st_ == 0);
    assert(call(&c, "NtQueryInformationFile", 5, h, 0x15010u, 0x16000u, 24u, 5u) == 0);
    assert(ld64(&c, 0x16008) == 3000 && c.mem[0x16015] == 0);
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 2500u, 0u, 0u) == 0);
    assert(ld(&c, 0x15014, 4) == 2500 && !memcmp(c.mem + 0x20000, iso + 21 * 2048, 2500));
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 2500u, 0u, 0u) == 0);
    assert(ld(&c, 0x15014, 4) == 500 && !memcmp(c.mem + 0x20000, iso + 21 * 2048 + 2500, 500));
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 10u, 0u, 0u) == 0xC0000011u);
    st64(&c, 0x15020, 2047);
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 2u, 0x15020u, 0u) == 0);
    assert(c.mem[0x20000] == (unsigned char)(2047 * 7) && c.mem[0x20001] == (unsigned char)(2048 * 7));
    assert(call(&c, "NtWriteFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 1u, 0u, 0u) == 0xC0000022u);

    /* A file mapped through a section shows the file's bytes. */
    assert(call(&c, "NtCreateSection", 7, 0x15030u, 0xf0005u, 0u, 0u, 2u, 0x8000000u, h) == 0);
    uint32_t section = ld(&c, 0x15030, 4);
    st(&c, 0x15034, 0, 4); st(&c, 0x15038, 0, 4);
    assert(call(&c, "NtMapViewOfSection", 10, section, 0xffffffffu, 0x15034u, 0u, 0u, 0u, 0x15038u, 1u, 0u, 2u) == 0);
    assert(!memcmp(c.mem + ld(&c, 0x15034, 4), iso + 21 * 2048, 3000));
    assert(call(&c, "NtClose", 1, section) == 0);

    /* The media is read-only; missing names are not found. */
    open_file(&c, "D:\\HELLO.TXT", 0x40000000u, 0u, &st_); assert(st_ == 0xC0000022u);
    open_file(&c, "D:\\nope.txt", 0x80000000u, 0u, &st_); assert(st_ == 0xC0000034u);
    open_file(&c, "D:\\SUB", 0x80000000u, 0x40u, &st_); assert(st_ == 0xC00000BAu);
    set_name(&c, "D:\\SUB\\DEEP.DAT");
    assert(call(&c, "NtQueryAttributesFile", 2, 0x15100u, 0x16000u) == 0 && ld(&c, 0x16020, 4) == 0x01u);
    set_name(&c, "D:\\SUB");
    assert(call(&c, "NtQueryAttributesFile", 2, 0x15100u, 0x16000u) == 0 && ld(&c, 0x16020, 4) == 0x11u);

    /* The current directory can be on the disc; relative names then open from it. */
    assert(win32_set_current_directory(&c, "D:\\sub") && !strcmp(g_current_dir, "D:\\sub"));
    assert(!win32_set_current_directory(&c, "D:\\SUB\\DEEP.DAT") && g_last_err == 267);
    assert(!win32_set_current_directory(&c, "D:\\missing") && g_last_err == 3);
    {
        char full[512];
        assert(win32_full_path("DEEP.DAT", full, sizeof full) && !strcmp(full, "D:\\sub\\DEEP.DAT"));
    }
    strcpy(g_current_dir, "C:\\Game");

    /* Directory listing: the root has no "." entries, subdirectories do; masks apply. */
    uint32_t root = open_file(&c, "D:\\", 0x80100000u, 0x21u, &st_);
    assert(st_ == 0);
    assert(call(&c, "NtQueryDirectoryFile", 11, root, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 0u, 0u, 1u) == 0);
    uint32_t first = 0x16000, second = first + ld(&c, first, 4);
    assert(has_name(&c, first, "HELLO.TXT") && ld64(&c, first + 40) == 9 && ld(&c, first + 56, 4) == 0x01u);
    assert(has_name(&c, second, "SUB") && ld(&c, second + 56, 4) == 0x11u && ld(&c, second, 4) == 0);
    assert(call(&c, "NtQueryDirectoryFile", 11, root, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 0u, 0u, 0u) == 0x80000006u);
    uint32_t sub = open_file(&c, "D:\\Sub\\", 0x80100000u, 0x21u, &st_);
    assert(st_ == 0);
    set_mask(&c, "*.DAT");
    assert(call(&c, "NtQueryDirectoryFile", 11, sub, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 1u, 0x15400u, 1u) == 0);
    assert(has_name(&c, 0x16000, "DEEP.DAT"));
    assert(call(&c, "NtQueryDirectoryFile", 11, sub, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 1u, 0u, 0u) == 0x80000006u);
    set_mask(&c, "*");
    assert(call(&c, "NtQueryDirectoryFile", 11, sub, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 0u, 0x15400u, 1u) == 0);
    assert(has_name(&c, 0x16000, "."));
    assert(call(&c, "NtClose", 1, sub) == 0);

    /* Volume: CD-ROM device, CDFS, the disc's label. */
    assert(call(&c, "NtQueryVolumeInformationFile", 5, root, 0x15010u, 0x16000u, 8u, 4u) == 0 && ld(&c, 0x16000, 4) == 3u);
    assert(call(&c, "NtQueryVolumeInformationFile", 5, root, 0x15010u, 0x16000u, 64u, 5u) == 0 &&
           ld(&c, 0x16008, 4) == 8 && ld(&c, 0x1600c, 2) == 'C');
    assert(call(&c, "NtQueryVolumeInformationFile", 5, root, 0x15010u, 0x16000u, 128u, 1u) == 0);
    assert(ld(&c, 0x1600c, 4) == 16 && ld(&c, 0x16012, 2) == 'D' && ld(&c, 0x16012 + 14, 2) == 'E');
    uint32_t serial_one = ld(&c, 0x16008, 4);

    /* Swap: requested from another thread, applied at a guest checkpoint. Handles on the
     * old disc go stale; the drive now holds disc two; the guest is told of removal and arrival. */
    cd_request_next_disc();
    assert(!strcmp(cd_label(), "DISC_ONE"));
    cd_poll(&c);
    assert(!strcmp(cd_label(), "DISC_TWO") && changes[0] == 1 && changes[1] == 1);
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 1u, 0u, 0u) == 0xC0000098u);
    assert(call(&c, "NtQueryDirectoryFile", 11, root, 0u, 0u, 0u, 0x15010u, 0x16000u, 4096u, 3u, 0u, 0u, 1u) == 0xC0000098u);
    assert(call(&c, "NtClose", 1, h) == 0 && call(&c, "NtClose", 1, root) == 0);
    h = open_file(&c, "D:\\HELLO.TXT", 0x80100000u, 0x40u, &st_);
    assert(st_ == 0);
    assert(call(&c, "NtReadFile", 9, h, 0u, 0u, 0u, 0x15010u, 0x20000u, 64u, 0u, 0u) == 0);
    assert(ld(&c, 0x15014, 4) == 12 && !memcmp(c.mem + 0x20000, "second disc!", 12));
    assert(call(&c, "NtQueryVolumeInformationFile", 5, h, 0x15010u, 0x16000u, 128u, 1u) == 0);
    assert(ld(&c, 0x16008, 4) != serial_one);
    cd_poll(&c); /* nothing pending */
    assert(changes[0] == 1);
    cd_request_next_disc(); cd_poll(&c); /* wraps to disc one */
    assert(!strcmp(cd_label(), "DISC_ONE") && changes[1] == 2);
    assert(call(&c, "NtClose", 1, h) == 0);

    /* The native menu can select a specific disc and append media safely. */
    char source[600];
    assert(cd_image_count() == 2 && cd_image_info(0, source, sizeof source) == 1 && !strcmp(source, one));
    assert(cd_add_image(one) == 0 && cd_image_count() == 2); /* duplicate */
    assert(cd_add_image("/no-such-disc.iso") == -1);
    assert(!cd_request_disc(5));
    assert(cd_request_disc(1) && cd_swap_status() == 1);
    cd_poll(&c); assert(cd_swap_status() == 2 && !strcmp(cd_label(), "DISC_TWO"));
    uint32_t generation = cd_generation();
    unlink(one);
    assert(cd_request_disc(0)); cd_poll(&c);
    assert(cd_swap_status() == -1 && cd_generation() == generation && !strcmp(cd_label(), "DISC_TWO"));

    unlink(one); unlink(two); rmdir(dir);
    puts("CD: ISO files, sections, directories, volume, and disc swap passed");
    return 0;
}
