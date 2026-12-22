/* Linux i386 host runtime: ELF32 loader, initial stack/auxv, and int 0x80 syscall ABI. */
#define _GNU_SOURCE
#include "rt.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

extern const uint32_t rn_image_entry;

static uint32_t g_brk_base = 0;
static uint32_t g_brk_cur  = 0;
static uint32_t g_mmap_cur = 0;

/* Minimal ELF32 structures */
typedef struct {
    uint8_t  e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version, e_entry, e_phoff, e_shoff, e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Elf32_Ehdr_Local;

typedef struct {
    uint32_t p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align;
} Elf32_Phdr_Local;

static int load_elf32_into_mem(Ctx *c, const char *path, uint32_t *entry_out) {
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 0; }
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *raw = (uint8_t *)malloc((size_t)fsz);
    if (!raw || fread(raw, 1, (size_t)fsz, f) != (size_t)fsz) {
        fclose(f); free(raw); return 0;
    }
    fclose(f);

    Elf32_Ehdr_Local eh;
    memcpy(&eh, raw, sizeof eh);
    *entry_out = eh.e_entry;

    uint32_t hi = 0;
    for (uint16_t i = 0; i < eh.e_phnum; ++i) {
        Elf32_Phdr_Local ph;
        memcpy(&ph, raw + eh.e_phoff + (size_t)i * eh.e_phentsize, sizeof ph);
        if (ph.p_type != 1 || ph.p_memsz == 0) continue; /* PT_LOAD */
        if (ph.p_vaddr + ph.p_memsz > c->memsz) {
            fprintf(stderr, "flatlift: segment 0x%08x+0x%x exceeds guest memory (%u MB)\n",
                    ph.p_vaddr, ph.p_memsz, c->memsz >> 20);
            free(raw);
            return 0;
        }
        memcpy(c->mem + ph.p_vaddr, raw + ph.p_offset, ph.p_filesz);
        if (ph.p_memsz > ph.p_filesz) {
            memset(c->mem + ph.p_vaddr + ph.p_filesz, 0, ph.p_memsz - ph.p_filesz);
        }
        if (ph.p_vaddr + ph.p_memsz > hi) hi = ph.p_vaddr + ph.p_memsz;
    }

    g_brk_base = (hi + 0xfffu) & ~0xfffu;
    g_brk_cur  = g_brk_base;
    free(raw);
    return 1;
}

static uint32_t linux_errno(int err) {
    return (uint32_t)(-err);
}

static int valid_range(Ctx *c, uint32_t addr, uint32_t len) {
    return addr >= LOW && (uint64_t)addr + len <= c->memsz;
}

void rn_syscall(Ctx *c) {
    uint32_t nr = c->r[EAX];
    uint32_t a0 = c->r[EBX], a1 = c->r[ECX], a2 = c->r[EDX];
    uint32_t a3 = c->r[ESI], a4 = c->r[EDI], a5 = c->r[EBP];
    (void)a3; (void)a4; (void)a5;

    switch (nr) {
        case 1:   /* exit */
        case 252: /* exit_group */
            c->exit_code = (int32_t)a0;
            c->exited = 1;
            c->halt = 1;
            c->why = "exit";
            return;

        case 3: { /* read(fd, buf, count) */
            if (!valid_range(c, a1, a2)) { c->r[EAX] = linux_errno(EFAULT); return; }
            ssize_t r = read((int)a0, c->mem + a1, a2);
            c->r[EAX] = r < 0 ? linux_errno(errno) : (uint32_t)r;
            return;
        }
        case 4: { /* write(fd, buf, count) */
            if (!valid_range(c, a1, a2)) { c->r[EAX] = linux_errno(EFAULT); return; }
            ssize_t r = write((int)a0, c->mem + a1, a2);
            c->r[EAX] = r < 0 ? linux_errno(errno) : (uint32_t)r;
            return;
        }
        case 5: { /* open(path, flags, mode) */
            if (!valid_range(c, a0, 1)) { c->r[EAX] = linux_errno(EFAULT); return; }
            int r = open((const char *)(c->mem + a0), (int)a1, (mode_t)a2);
            c->r[EAX] = r < 0 ? linux_errno(errno) : (uint32_t)r;
            return;
        }
        case 6: { /* close(fd) */
            int r = close((int)a0);
            c->r[EAX] = r < 0 ? linux_errno(errno) : 0u;
            return;
        }
        case 19: { /* lseek(fd, off, whence) */
            off_t r = lseek((int)a0, (int32_t)a1, (int)a2);
            c->r[EAX] = r < 0 ? linux_errno(errno) : (uint32_t)r;
            return;
        }
        case 20: /* getpid */
            c->r[EAX] = (uint32_t)getpid();
            return;

        case 45: { /* brk(addr) */
            if (a0 == 0) {
                c->r[EAX] = g_brk_cur;
            } else if (a0 >= g_brk_base && a0 < g_mmap_cur) {
                g_brk_cur = a0;
                c->r[EAX] = g_brk_cur;
            } else {
                c->r[EAX] = g_brk_cur;
            }
            return;
        }
        case 78: { /* gettimeofday(tv, tz) */
            struct timeval tv;
            gettimeofday(&tv, NULL);
            if (a0 && valid_range(c, a0, 8)) {
                st(c, a0, (uint32_t)tv.tv_sec, 4);
                st(c, a0 + 4, (uint32_t)tv.tv_usec, 4);
            }
            c->r[EAX] = 0;
            return;
        }
        case 91: /* munmap */
            c->r[EAX] = 0;
            return;

        case 122: { /* uname(buf) */
            if (!valid_range(c, a0, 65 * 5)) { c->r[EAX] = linux_errno(EFAULT); return; }
            memset(c->mem + a0, 0, 65 * 5);
            strcpy((char *)(c->mem + a0 + 0), "Linux");
            strcpy((char *)(c->mem + a0 + 65), "flatlift");
            strcpy((char *)(c->mem + a0 + 130), "6.0.0");
            strcpy((char *)(c->mem + a0 + 195), "#1 SMP");
            strcpy((char *)(c->mem + a0 + 260), "i686");
            c->r[EAX] = 0;
            return;
        }
        case 146: { /* writev(fd, iov, iovcnt) */
            if (!valid_range(c, a1, a2 * 8u)) { c->r[EAX] = linux_errno(EFAULT); return; }
            uint32_t total = 0;
            for (uint32_t i = 0; i < a2; ++i) {
                uint32_t base = ld(c, a1 + i * 8u, 4);
                uint32_t len  = ld(c, a1 + i * 8u + 4u, 4);
                if (!valid_range(c, base, len)) { c->r[EAX] = linux_errno(EFAULT); return; }
                ssize_t r = write((int)a0, c->mem + base, len);
                if (r < 0) { c->r[EAX] = linux_errno(errno); return; }
                total += (uint32_t)r;
            }
            c->r[EAX] = total;
            return;
        }
        case 192: { /* mmap2(addr, len, prot, flags, fd, pgoff) */
            uint32_t len = (a1 + 0xfffu) & ~0xfffu;
            if (len == 0 || g_mmap_cur <= g_brk_cur + len + 0x10000u) {
                c->r[EAX] = linux_errno(ENOMEM);
                return;
            }
            g_mmap_cur -= len;
            memset(c->mem + g_mmap_cur, 0, len);
            c->r[EAX] = g_mmap_cur;
            return;
        }
        case 243: { /* set_thread_area(user_desc *) */
            if (!valid_range(c, a0, 16)) { c->r[EAX] = linux_errno(EFAULT); return; }
            uint32_t base = ld(c, a0 + 4, 4);
            st(c, a0, 6u, 4); /* entry_number = 6 */
            c->gs = base;
            c->r[EAX] = 0;
            return;
        }
        case 265: { /* clock_gettime(clk_id, timespec32 *) */
            struct timespec ts;
            if (clock_gettime((clockid_t)a0, &ts) < 0) { c->r[EAX] = linux_errno(errno); return; }
            if (a1 && valid_range(c, a1, 8)) {
                st(c, a1, (uint32_t)ts.tv_sec, 4);
                st(c, a1 + 4, (uint32_t)ts.tv_nsec, 4);
            }
            c->r[EAX] = 0;
            return;
        }
        default:
            fprintf(stderr, "flatlift: unhandled Linux i386 syscall %u (ebx=0x%x ecx=0x%x edx=0x%x)\n",
                    nr, a0, a1, a2);
            c->r[EAX] = linux_errno(ENOSYS);
            return;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <elf32_binary> [guest_args...]\n", argv[0]);
        return 2;
    }

    uint32_t mem_mb = 256;
    const char *env_mb = getenv("FL_MEM_MB");
    if (env_mb && *env_mb) mem_mb = (uint32_t)strtoul(env_mb, NULL, 10);
    if (mem_mb < 16) mem_mb = 16;

    static Ctx ctx;
    Ctx *c = &ctx;
    c->memsz = mem_mb << 20;
    c->mem = (uint8_t *)calloc(1, c->memsz);
    if (!c->mem) {
        fprintf(stderr, "flatlift: failed to allocate %u MB guest memory\n", mem_mb);
        return 2;
    }

    uint32_t entry = rn_image_entry;
    if (!load_elf32_into_mem(c, argv[1], &entry)) return 2;

    /* Reserve top 2 MB for guest stack; mmap2 grows down below that. */
    uint32_t stack_top = c->memsz - 0x1000u;
    g_mmap_cur = c->memsz - (2u << 20);

    /* Push guest argv strings onto stack */
    int gargc = argc - 1;
    uint32_t sp = stack_top;
    uint32_t arg_ptrs[64];
    if (gargc > 64) gargc = 64;
    for (int i = gargc - 1; i >= 0; --i) {
        uint32_t len = (uint32_t)strlen(argv[i + 1]) + 1u;
        sp -= len;
        memcpy(c->mem + sp, argv[i + 1], len);
        arg_ptrs[i] = sp;
    }
    sp &= ~15u;

    /* auxv: AT_PAGESZ (6) = 4096, AT_NULL (0) */
    sp -= 8; st(c, sp, 0u, 4); st(c, sp + 4, 0u, 4);
    sp -= 8; st(c, sp, 6u, 4); st(c, sp + 4, 4096u, 4);
    /* envp = { NULL } */
    sp -= 4; st(c, sp, 0u, 4);
    /* argv = { arg_ptrs..., NULL } */
    sp -= 4; st(c, sp, 0u, 4);
    for (int i = gargc - 1; i >= 0; --i) {
        sp -= 4;
        st(c, sp, arg_ptrs[i], 4);
    }
    /* argc */
    sp -= 4; st(c, sp, (uint32_t)gargc, 4);

    finit(c);
    c->r[ESP] = sp;
    rn_call(c, entry);

    if (c->exited) return c->exit_code;
    if (c->halt) {
        fprintf(stderr, "flatlift: HALT at 0x%08x: %s\n", c->halt_at, c->why ? c->why : "unknown");
        fprintf(stderr, "  eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x\n",
                c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
        return 1;
    }
    return 0;
}
