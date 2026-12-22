"""Differential test of tracked vs untracked x87 translation across precision modes, ftop values, and tricky CFGs."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parent.parent
build = pathlib.Path(sys.argv[1]).resolve()
flatlift = build / "flatlift"

ASM_SRC = r'''
.intel_syntax noprefix
.section .text

.global _start
_start:
    mov eax, 1
    xor ebx, ebx
    int 0x80

/* 1. Leaf dot product (net depth 0): float dot3(const float *a, const float *b, float *out) */
.global fn_dot3
.type fn_dot3, @function
fn_dot3:
    mov eax, [esp+4]
    mov ecx, [esp+8]
    mov edx, [esp+12]
    fld DWORD PTR [eax]
    fmul DWORD PTR [ecx]
    fld DWORD PTR [eax+4]
    fmul DWORD PTR [ecx+4]
    faddp st(1), st(0)
    fld DWORD PTR [eax+8]
    fmul DWORD PTR [ecx+8]
    faddp st(1), st(0)
    fstp DWORD PTR [edx]
    ret

/* 2. Float return (net depth +1): float vec_len(const float *a) */
.global fn_vec_len
.type fn_vec_len, @function
fn_vec_len:
    mov eax, [esp+4]
    fld DWORD PTR [eax]
    fmul st(0), st(0)
    fld DWORD PTR [eax+4]
    fmul st(0), st(0)
    faddp st(1), st(0)
    fld DWORD PTR [eax+8]
    fmul st(0), st(0)
    faddp st(1), st(0)
    fsqrt
    ret

/* 3. Caller-input pop (net depth -1): int ftol_like(st0 -> eax) */
.global fn_ftol
.type fn_ftol, @function
fn_ftol:
    sub esp, 8
    fistp DWORD PTR [esp]
    mov eax, [esp]
    add esp, 8
    ret

/* 4. Conditional modify of caller input st(0) (net depth 0, live-in st(0)) */
.global fn_cond_neg
.type fn_cond_neg, @function
fn_cond_neg:
    mov eax, [esp+4]
    test eax, eax
    jz .Lcn_done
    fchs
.Lcn_done:
    ret

/* 5. fxch across branches (net depth 0) */
.global fn_fxch_branch
.type fn_fxch_branch, @function
fn_fxch_branch:
    mov eax, [esp+4]
    mov ecx, [esp+8]
    mov edx, [esp+12]
    fld DWORD PTR [eax]
    fld DWORD PTR [eax+4]
    test ecx, ecx
    jz .Lfx_no
    fxch st(1)
.Lfx_no:
    fsubp st(1), st(0)
    fstp DWORD PTR [edx]
    ret

/* 6. Caller calling float-returning callee + void callee on one branch with live x87 value */
.global fn_void_helper
.type fn_void_helper, @function
fn_void_helper:
    mov eax, [esp+4]
    add eax, 7
    ret

.global fn_call_mix
.type fn_call_mix, @function
fn_call_mix:
    push ebx
    mov ebx, [esp+8]   /* ptr a */
    mov ecx, [esp+12]  /* flag */
    mov edx, [esp+16]  /* out */
    fld DWORD PTR [ebx+12] /* push extra value, depth = 1 */
    push ebx
    call fn_vec_len        /* depth 1 -> 2 */
    add esp, 4
    test ecx, ecx
    jz .Lcm_skip
    push ecx
    call fn_void_helper    /* depth 2 -> 2 on one branch only */
    add esp, 4
.Lcm_skip:
    faddp st(1), st(0)     /* depth 2 -> 1 */
    call fn_ftol           /* depth 1 -> 0, pops st(0) into eax */
    mov [edx], eax
    pop ebx
    ret

/* 7. fldcw precision switch mid-function (net depth 0) */
.global fn_fldcw_switch
.type fn_fldcw_switch, @function
fn_fldcw_switch:
    sub esp, 8
    mov eax, [esp+12]
    mov edx, [esp+16]
    fnstcw WORD PTR [esp]
    movzx ecx, WORD PTR [esp]
    and ecx, 0xfcff        /* single precision */
    mov [esp+2], cx
    fldcw WORD PTR [esp+2]
    fld QWORD PTR [eax]
    fmul QWORD PTR [eax+8]
    fstp QWORD PTR [edx]
    or ecx, 0x0200         /* double precision */
    mov [esp+2], cx
    fldcw WORD PTR [esp+2]
    fld QWORD PTR [eax]
    fmul QWORD PTR [eax+8]
    fstp QWORD PTR [edx+8]
    fldcw WORD PTR [esp]   /* restore */
    add esp, 8
    ret

/* 8. fcom + fnstsw ax + sahf (checks TOP bits in AX and compare flags) */
.global fn_compare
.type fn_compare, @function
fn_compare:
    mov eax, [esp+4]
    fld DWORD PTR [eax]
    fcomp DWORD PTR [eax+4]
    fnstsw ax
    mov ecx, eax
    sahf
    mov eax, 0
    ja .Lcmp_gt
    jb .Lcmp_lt
    mov eax, 1
    jmp .Lcmp_end
.Lcmp_gt:
    mov eax, 2
    jmp .Lcmp_end
.Lcmp_lt:
    mov eax, 3
.Lcmp_end:
    mov edx, ecx
    ret

/* 9. Transcendentals & fcmov (net depth 0) */
.global fn_trans
.type fn_trans, @function
fn_trans:
    mov eax, [esp+4]
    mov edx, [esp+8]
    fld DWORD PTR [eax]
    fsincos
    faddp st(1), st(0)
    fld DWORD PTR [eax+4]
    fcomi st(0), st(1)
    fcmovb st(0), st(1)
    fstp DWORD PTR [edx]
    fstp st(0)
    ret

/* 10. Depth mismatch (must fall back gracefully and still match!) */
.global fn_depth_mismatch
.type fn_depth_mismatch, @function
fn_depth_mismatch:
    mov eax, [esp+4]
    mov ecx, [esp+8]
    mov edx, [esp+12]
    fld DWORD PTR [eax]
    test ecx, ecx
    jz .Ldm_one
    fld DWORD PTR [eax+4]
    faddp st(1), st(0)
    jmp .Ldm_join
.Ldm_one:
    fld DWORD PTR [eax+8]
.Ldm_join:
    /* depth is 1 from branch 1, 2 from branch 2 */
    fstp DWORD PTR [edx]
    test ecx, ecx
    jnz .Ldm_done
    fstp st(0)
.Ldm_done:
    ret

/* 11. Rebased indirect call at d==0 returning void, then float math (tracked via rebase) */
.global fn_indirect_void
.type fn_indirect_void, @function
fn_indirect_void:
    push ebx
    mov ebx, [esp+8]   /* ptr a */
    mov eax, [esp+12]  /* fn ptr (fn_void_helper) */
    mov edx, [esp+16]  /* out */
    fld DWORD PTR [ebx]
    fmul DWORD PTR [ebx+4]
    fstp DWORD PTR [edx]
    push 5
    call eax
    add esp, 4
    fld DWORD PTR [ebx+8]
    fadd DWORD PTR [edx]
    fstp DWORD PTR [edx+4]
    pop ebx
    ret

/* 12. Rebased indirect call at d==0 returning float, consumed by fstp (tracked via rebase) */
.global fn_indirect_float
.type fn_indirect_float, @function
fn_indirect_float:
    push ebx
    mov ebx, [esp+8]   /* ptr a */
    mov eax, [esp+12]  /* fn ptr (fn_vec_len) */
    mov edx, [esp+16]  /* out */
    push ebx
    call eax
    add esp, 4
    fmul DWORD PTR [ebx+12]
    fstp DWORD PTR [edx]
    pop ebx
    ret
'''

HARNESS_SRC = r'''
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dlfcn.h>
#include "rt.h"

typedef void (*fn_t)(Ctx *);

static uint32_t rng_state = 0x12345678u;
static uint32_t xrand(void) {
    uint32_t x = rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    return rng_state = x;
}
static float rand_float(void) {
    int32_t v = (int32_t)(xrand() % 20001u) - 10000;
    return (float)v / 137.0f;
}
static double rand_double(void) {
    int32_t v = (int32_t)(xrand() % 2000001u) - 1000000;
    return (double)v / 13731.0;
}

static int compare_ctx(const char *name, const Ctx *a, const Ctx *b,
                       const uint8_t *ma, const uint8_t *mb, uint32_t out_addr, uint32_t out_len) {
    if (a->halt != b->halt) { fprintf(stderr, "%s: halt %u vs %u\n", name, a->halt, b->halt); return 1; }
    for (int i = 0; i < 8; ++i) {
        if (a->r[i] != b->r[i]) { fprintf(stderr, "%s: r[%d] 0x%x vs 0x%x\n", name, i, a->r[i], b->r[i]); return 1; }
    }
    if (a->ftop != b->ftop) { fprintf(stderr, "%s: ftop %u vs %u\n", name, a->ftop, b->ftop); return 1; }
    if (a->ftag != b->ftag) { fprintf(stderr, "%s: ftag 0x%x vs 0x%x\n", name, a->ftag, b->ftag); return 1; }
    if (a->fcw != b->fcw)   { fprintf(stderr, "%s: fcw 0x%x vs 0x%x\n", name, a->fcw, b->fcw); return 1; }
    if (a->fsw != b->fsw)   { fprintf(stderr, "%s: fsw 0x%x vs 0x%x\n", name, a->fsw, b->fsw); return 1; }
    for (int p = 0; p < 8; ++p) {
        if (a->ftag & (1u << p)) {
            uint64_t ba, bb;
            memcpy(&ba, &a->st[p], 8);
            memcpy(&bb, &b->st[p], 8);
            if (ba != bb) {
                fprintf(stderr, "%s: st[%d] (live) 0x%016llx (%g) vs 0x%016llx (%g)\n",
                        name, p, (unsigned long long)ba, a->st[p], (unsigned long long)bb, b->st[p]);
                return 1;
            }
        }
    }
    if (out_len && memcmp(ma + out_addr, mb + out_addr, out_len) != 0) {
        fprintf(stderr, "%s: output memory differs\n", name);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 4) return 2;
    void *dl_new = dlopen(argv[1], RTLD_NOW);
    void *dl_old = dlopen(argv[2], RTLD_NOW);
    if (!dl_new || !dl_old) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }

    const uint32_t memsz = 0x200000u;
    uint8_t *m_new = calloc(1, memsz);
    uint8_t *m_old = calloc(1, memsz);
    const uint32_t DATA_A = 0x40000u;
    const uint32_t DATA_B = 0x41000u;
    const uint32_t DATA_OUT = 0x42000u;
    const uint32_t STACK = 0x180000u;
    const uint32_t RET_ADDR = 0x1f0000u;

    /* Parse symbol_name=f_hex:addr pairs from argv[3..] */
    uint32_t g_void_addr = 0, g_veclen_addr = 0;
    for (int ai = 3; ai < argc; ++ai) {
        if (strncmp(argv[ai], "fn_void_helper=", 15) == 0) {
            const char *c = strchr(argv[ai], ':');
            if (c) g_void_addr = (uint32_t)strtoul(c + 1, NULL, 16);
        } else if (strncmp(argv[ai], "fn_vec_len=", 11) == 0) {
            const char *c = strchr(argv[ai], ':');
            if (c) g_veclen_addr = (uint32_t)strtoul(c + 1, NULL, 16);
        }
    }
    for (int ai = 3; ai < argc; ++ai) {
        char *eq = strchr(argv[ai], '=');
        if (!eq) continue;
        *eq = 0;
        char *col = strchr(eq + 1, ':');
        if (col) *col = 0;
        const char *name = argv[ai];
        const char *fsym = eq + 1;
        fn_t f_new = (fn_t)dlsym(dl_new, fsym);
        fn_t f_old = (fn_t)dlsym(dl_old, fsym);
        if (!f_new || !f_old) { fprintf(stderr, "missing %s (%s)\n", name, fsym); return 1; }

        for (int prec = 0; prec < 2; ++prec) {
            uint32_t fcw = prec == 0 ? 0x007fu : 0x027fu; /* single vs double */
            for (int ftop = 0; ftop < 8; ++ftop) {
                for (int trial = 0; trial < 32; ++trial) {
                    Ctx ca, cb;
                    memset(&ca, 0, sizeof ca);
                    ca.mem = m_new;
                    ca.memsz = memsz;
                    ca.fcw = fcw;
                    ca.ftop = (uint32_t)ftop;
                    /* Seed 1 or 2 caller values on the stack */
                    int ncaller = (strcmp(name, "fn_ftol") == 0 || strcmp(name, "fn_cond_neg") == 0) ? 2 : (trial & 1);
                    for (int k = 0; k < ncaller; ++k) {
                        uint32_t p = (ca.ftop + (uint32_t)k) & 7u;
                        ca.st[p] = rand_double();
                        ca.ftag |= 1u << p;
                    }
                    for (int p = 0; p < 8; ++p) {
                        if (!(ca.ftag & (1u << p))) ca.st[p] = findef();
                    }

                    /* Populate data buffers */
                    if (strcmp(name, "fn_fldcw_switch") == 0) {
                        double da = rand_double(), db = rand_double();
                        memcpy(m_new + DATA_A, &da, 8);
                        memcpy(m_new + DATA_A + 8, &db, 8);
                    } else {
                        for (int k = 0; k < 4; ++k) {
                            float fa = rand_float(), fb = rand_float();
                            memcpy(m_new + DATA_A + k * 4, &fa, 4);
                            memcpy(m_new + DATA_B + k * 4, &fb, 4);
                        }
                    }
                    memset(m_new + DATA_OUT, 0xcc, 32);

                    /* Set up stack arguments */
                    uint32_t sp = STACK;
                    uint32_t args[3] = {0, 0, 0};
                    if (strcmp(name, "fn_dot3") == 0) {
                        args[0] = DATA_A; args[1] = DATA_B; args[2] = DATA_OUT;
                    } else if (strcmp(name, "fn_vec_len") == 0) {
                        args[0] = DATA_A;
                    } else if (strcmp(name, "fn_cond_neg") == 0) {
                        args[0] = (uint32_t)(trial & 1);
                    } else if (strcmp(name, "fn_fxch_branch") == 0 || strcmp(name, "fn_call_mix") == 0 || strcmp(name, "fn_depth_mismatch") == 0) {
                        args[0] = DATA_A; args[1] = (uint32_t)(trial & 1); args[2] = DATA_OUT;
                    } else if (strcmp(name, "fn_indirect_void") == 0) {
                        args[0] = DATA_A; args[1] = g_void_addr; args[2] = DATA_OUT;
                    } else if (strcmp(name, "fn_indirect_float") == 0) {
                        args[0] = DATA_A; args[1] = g_veclen_addr; args[2] = DATA_OUT;
                    } else if (strcmp(name, "fn_fldcw_switch") == 0 || strcmp(name, "fn_trans") == 0) {
                        args[0] = DATA_A; args[1] = DATA_OUT;
                    } else if (strcmp(name, "fn_compare") == 0) {
                        args[0] = DATA_A;
                        if ((trial & 3) == 0) memcpy(m_new + DATA_A + 4, m_new + DATA_A, 4); /* equal */
                    }
                    memcpy(m_new + sp, &RET_ADDR, 4);
                    memcpy(m_new + sp + 4, &args[0], 4);
                    memcpy(m_new + sp + 8, &args[1], 4);
                    memcpy(m_new + sp + 12, &args[2], 4);
                    ca.r[ESP] = sp;

                    memcpy(m_old, m_new, memsz);
                    cb = ca;
                    cb.mem = m_old;

                    f_new(&ca);
                    f_old(&cb);

                    if (compare_ctx(name, &ca, &cb, m_new, m_old, DATA_OUT, 32)) {
                        fprintf(stderr, "FAILED %s prec=%d ftop=%d trial=%d\n", name, prec, ftop, trial);
                        return 1;
                    }
                }
            }
        }
    }
    free(m_new);
    free(m_old);
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="flatlift-x87-") as tmp:
    work = pathlib.Path(tmp)
    asm_path = work / "guest.S"
    asm_path.write_text(ASM_SRC)
    subprocess.run(["as", "--32", str(asm_path), "-o", str(work / "guest.o")], check=True)
    subprocess.run(["ld", "-m", "elf_i386", "-o", str(work / "guest"), str(work / "guest.o")], check=True)

    # Extract function symbols via nm
    nm_out = subprocess.check_output(["nm", str(work / "guest")], text=True)
    sym_args = []
    for line in nm_out.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2].startswith("fn_"):
            addr = int(parts[0], 16)
            sym_args.append(f"{parts[2]}=f_{addr:x}:{addr:x}")
    assert len(sym_args) >= 12, sym_args

    # Lift tracked (new) and untracked (old)
    out_new = subprocess.check_output(
        [str(flatlift), "--recomp", str(work / "guest"), "-o", str(work / "gen_new")],
        text=True,
    )
    print(out_new, end="")
    assert "x87 stack tracking:" in out_new, out_new
    assert "depth mismatch" in out_new, out_new

    subprocess.run(
        [str(flatlift), "--recomp", str(work / "guest"), "--no-x87-track", "-o", str(work / "gen_old")],
        check=True,
    )

    # Verify tracked code actually uses locals (f7) and not fpush in fn_dot3
    gen_new_c = (work / "gen_new" / "guest_000.c").read_text()
    assert "fround_s(rn_fsingle" in gen_new_c
    assert "rn_ftop0" in gen_new_c

    # Compile both lifted outputs into shared libraries (with real dispatch.c for indirect calls)
    stub_c = work / "stub.c"
    stub_c.write_text('#include "rt.h"\nvoid rn_host_call(Ctx *c, uint32_t t){(void)t;c->halt=1;}\nvoid rn_syscall(Ctx *c){(void)c;}\n')
    for tag in ("new", "old"):
        srcs = sorted((work / f"gen_{tag}").glob("*.c"))
        subprocess.run(
            ["cc", "-O2", "-fwrapv", "-shared", "-fPIC",
             "-I" + str(root / "runtime"), "-I" + str(work / f"gen_{tag}"),
             *map(str, srcs), str(root / "runtime/dispatch.c"), str(stub_c), "-lm", "-o", str(work / f"lib_{tag}.so")],
            check=True,
        )

    harness_c = work / "harness.c"
    harness_c.write_text(HARNESS_SRC)
    subprocess.run(
        ["cc", "-O2", "-I" + str(root / "runtime"), str(harness_c), "-ldl", "-lm", "-o", str(work / "harness")],
        check=True,
    )
    subprocess.run(
        [str(work / "harness"), str(work / "lib_new.so"), str(work / "lib_old.so"), *sym_args],
        check=True,
    )
    print(f"x87_track differential test PASSED ({len(sym_args)} functions x 2 precisions x 8 ftop x 32 trials)")
