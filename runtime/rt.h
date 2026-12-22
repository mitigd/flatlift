/* Pure C11 guest CPU state and helpers shared by lifted code and any OS host (Linux, Windows, WASM). */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };

typedef struct Ctx {
    uint32_t r[8];
    uint8_t *mem;
    uint32_t memsz;
    uint32_t ret;
    uint32_t halt, halt_at;
    const char *why;
    uint32_t fs, gs;
    int32_t cf, zf, sf, of, pf, df, af;
    uint32_t eflx;
    uint32_t fcw, fsw, ftop, ftag;
    double st[8];
    int32_t exit_code;
    int32_t exited;
    uint64_t mm[8]; /* appended MMX registers preserve the older field offsets */
    uint32_t jump_target; /* pending CRT longjmp; unwind lifted calls to its continuation */
} Ctx;

#define LOW 0x10000u
#define HOST_BASE 0xe0000000u

typedef struct RnImport {
    uint32_t slot_va;
    uint32_t guest_va;
    const char *dll;
    const char *name;
} RnImport;

typedef struct RnImage {
    const char *name;
    const char *path;
    uint32_t base;
    uint32_t size;
    uint32_t entry;
    int is_dll;
} RnImage;

#ifdef RN_REF_MAP
extern unsigned char rn_ref_unmapped[1u << 20];
#define REF_GAP(a, n) (rn_ref_unmapped[(uint32_t)(a) >> 12] || rn_ref_unmapped[(uint32_t)((a) + (n) - 1u) >> 12])
#define RN_BULK 0
#else
#define REF_GAP(a, n) 0
#define RN_BULK 1
#endif

#ifdef RN_LIFTED
#define CHK(a, n, at) do { if ((uint32_t)((a) - LOW) > rn_sz - (n) || REF_GAP(a, n)) { c->halt_at = (at); c->why = "memory fault"; goto trap; } } while (0)
#else
#define CHK(a, n, at) do { if ((uint32_t)((a) - LOW) > c->memsz - LOW - (n) || REF_GAP(a, n)) { c->halt_at = (at); c->why = "memory fault"; goto trap; } } while (0)
#endif
#define TRAP(at, msg) do { c->halt_at = (at); c->why = (msg); goto trap; } while (0)

static inline uint32_t ld(Ctx *c, uint32_t a, int n) { uint32_t v = 0; memcpy(&v, c->mem + a, (size_t)n); return v; }
static inline void st(Ctx *c, uint32_t a, uint32_t v, int n) { memcpy(c->mem + a, &v, (size_t)n); }
static inline float ldf(Ctx *c, uint32_t a) { float v; memcpy(&v, c->mem + a, 4); return v; }
static inline double ldd(Ctx *c, uint32_t a) { double v; memcpy(&v, c->mem + a, 8); return v; }
static inline void stf(Ctx *c, uint32_t a, float v) { memcpy(c->mem + a, &v, 4); }
static inline void std_(Ctx *c, uint32_t a, double v) { memcpy(c->mem + a, &v, 8); }
static inline uint64_t ld64(Ctx *c, uint32_t a) { uint64_t v; memcpy(&v, c->mem + a, 8); return v; }
static inline void st64(Ctx *c, uint32_t a, uint64_t v) { memcpy(c->mem + a, &v, 8); }
static inline int par(uint32_t v) { return !__builtin_parity(v & 0xffu); }

/* Runtime dispatch & OS hooks */
void rn_call(Ctx *c, uint32_t target);
/* Nonzero if target is the entry of a lifted function. */
int rn_is_lifted_entry(uint32_t target);
void rn_thread_checkpoint(Ctx *c);
void rn_host_call(Ctx *c, uint32_t target);
void rn_syscall(Ctx *c);
uint64_t rn_rdtsc(Ctx *c);
void rn_cpuid(Ctx *c, uint32_t *a, uint32_t *b, uint32_t *cc, uint32_t *d);

/* ---- x87 helpers -------------------------------------------------------- */
#define FC0 0x0100u
#define FC2 0x0400u
#define FC3 0x4000u
#define FIE 0x0001u
#define FZE 0x0004u
#define FSF 0x0040u

/* The x87 stack helpers run tens of thousands of times in lifted code; gcc
 * otherwise calls out-of-line copies in large functions. */
static inline __attribute__((always_inline)) double *fr(Ctx *c, int i) { return &c->st[(c->ftop + i) & 7]; }
static inline uint64_t dbits(double v) { uint64_t b; memcpy(&b, &v, 8); return b; }
static inline double bitsd(uint64_t b) { double v; memcpy(&v, &b, 8); return v; }
static inline double findef(void) { return bitsd(0xfff8000000000000ull); }
static inline __attribute__((always_inline)) double fround(Ctx *c, double v) { return ((c->fcw >> 8) & 3) == 0 ? (double)(float)v : v; }
static inline __attribute__((always_inline)) double fround_s(int single, double v) { return single ? (double)(float)v : v; }
static inline __attribute__((always_inline)) uint32_t ftag_rot(uint32_t m, uint32_t top) { return ((m << top) | (m >> (8u - top))) & 0xffu; }

static inline double fx1(Ctx *c, double a, double r) {
    if (r == r) return r;
    if (a != a) return bitsd(dbits(a) | 0x8000000000000ull);
    c->fsw |= FIE;
    return findef();
}

static inline double fx2(Ctx *c, double a, double b, double r) {
    if (r == r) return r;
    if (a != a) return bitsd(dbits(a) | 0x8000000000000ull);
    if (b != b) return bitsd(dbits(b) | 0x8000000000000ull);
    c->fsw |= FIE;
    return findef();
}

/* On x86-64 hosts SSE arithmetic already gives fx2's results: the first NaN
 * operand, quieted, else the default NaN 0xfff8... (== findef). fx2 only adds
 * the sticky IE bit in FSW, which games don't test, and its NaN check cost a
 * third of the samples in x87-heavy functions. Define RN_X87_EXACT_NAN for
 * the exact path; other hosts (ARM's default NaN is positive) always use it. */
#if defined(__x86_64__) && !defined(RN_X87_EXACT_NAN)
#define FADD(a, b) ((a) + (b))
#define FSUB(a, b) ((a) - (b))
#define FMUL(a, b) ((a) * (b))
#define FDIV(a, b) ((a) / (b))
#else
#define FADD(a, b) fx2(c, (a), (b), (a) + (b))
#define FSUB(a, b) fx2(c, (a), (b), (a) - (b))
#define FMUL(a, b) fx2(c, (a), (b), (a) * (b))
#define FDIV(a, b) fx2(c, (a), (b), (a) / (b))
#endif
#define FSQRT(a)   sqrt(a)

static inline __attribute__((always_inline)) void fpush(Ctx *c, double v) {
    c->ftop = (c->ftop - 1u) & 7u;
    if (c->ftag & (1u << c->ftop)) { v = findef(); c->fsw |= FIE | FSF | 0x200u; }
    c->st[c->ftop] = v;
    c->ftag |= 1u << c->ftop;
}

static inline __attribute__((always_inline)) void fpop(Ctx *c) {
    c->st[c->ftop] = findef();
    c->ftag &= ~(1u << c->ftop);
    c->ftop = (c->ftop + 1u) & 7u;
}

static inline void ffree(Ctx *c, int i) {
    *fr(c, i) = findef();
    c->ftag &= ~(1u << ((c->ftop + i) & 7u));
}

static inline void finit(Ctx *c) {
    c->fcw = 0x037fu;
    c->fsw = 0;
    c->ftop = 0;
    c->ftag = 0;
    for (int k = 0; k < 8; ++k) c->st[k] = findef();
}

static inline double ldext(Ctx *c, uint32_t a) {
    unsigned char b[16] = {0};
    memcpy(b, c->mem + a, 10);
    long double ld;
    memcpy(&ld, b, sizeof ld);
    return (double)ld;
}
static inline void stext(Ctx *c, uint32_t a, double v) {
    long double ld = (long double)v;
    unsigned char b[16] = {0};
    memcpy(b, &ld, 10);
    memcpy(c->mem + a, b, 10);
}
static inline double ldfx(Ctx *c, uint32_t a) { return (double)ldf(c, a); }
static inline double lddx(Ctx *c, uint32_t a) { return ldd(c, a); }
/* Lifted code passes rn_m, its local copy of c->mem. A guest store through
 * uint8_t* may alias any object, c->mem included, so indexing through c makes
 * the compiler reload the base pointer after every store. */
static inline uint32_t mld(const uint8_t *m, uint32_t a, int n) { uint32_t v = 0; memcpy(&v, m + a, (size_t)n); return v; }
static inline void mst(uint8_t *m, uint32_t a, uint32_t v, int n) { memcpy(m + a, &v, (size_t)n); }
static inline float mldf(const uint8_t *m, uint32_t a) { float v; memcpy(&v, m + a, 4); return v; }
static inline double mldd(const uint8_t *m, uint32_t a) { double v; memcpy(&v, m + a, 8); return v; }
static inline void mstf(uint8_t *m, uint32_t a, float v) { memcpy(m + a, &v, 4); }
static inline void mstd(uint8_t *m, uint32_t a, double v) { memcpy(m + a, &v, 8); }
static inline uint64_t mld64(const uint8_t *m, uint32_t a) { uint64_t v; memcpy(&v, m + a, 8); return v; }
static inline void mst64(uint8_t *m, uint32_t a, uint64_t v) { memcpy(m + a, &v, 8); }
static inline double mldfx(const uint8_t *m, uint32_t a) { return (double)mldf(m, a); }
static inline double mlddx(const uint8_t *m, uint32_t a) { return mldd(m, a); }
static inline double mldext(const uint8_t *m, uint32_t a) {
    unsigned char b[16] = {0};
    memcpy(b, m + a, 10);
    long double ld;
    memcpy(&ld, b, sizeof ld);
    return (double)ld;
}
static inline void mstext(uint8_t *m, uint32_t a, double v) {
    long double ld = (long double)v;
    unsigned char b[16] = {0};
    memcpy(b, &ld, 10);
    memcpy(m + a, b, 10);
}
static inline float fst32(Ctx *c, double v) { (void)c; return (float)v; }
static inline __attribute__((always_inline)) void fset(Ctx *c, int i, double v) { *fr(c, i) = fround(c, v); }

static inline uint32_t fstsw(Ctx *c) {
    return (c->fsw & ~0x3800u) | ((c->ftop & 7u) << 11);
}
static inline __attribute__((always_inline)) uint32_t fstsw_top(Ctx *c, uint32_t top) {
    return (c->fsw & ~0x3800u) | ((top & 7u) << 11);
}

static inline __attribute__((always_inline)) void fcom(Ctx *c, double a, double b) {
    c->fsw &= ~(FC0 | FC2 | FC3);
    if (a != a || b != b) c->fsw |= FC0 | FC2 | FC3 | FIE;
    else if (a < b) c->fsw |= FC0;
    else if (a == b) c->fsw |= FC3;
}

static inline __attribute__((always_inline)) void fucom(Ctx *c, double a, double b) {
    c->fsw &= ~(FC0 | FC2 | FC3);
    if (a != a || b != b) c->fsw |= FC0 | FC2 | FC3;
    else if (a < b) c->fsw |= FC0;
    else if (a == b) c->fsw |= FC3;
}

static inline double frnd(Ctx *c, double v) {
    switch ((c->fcw >> 10) & 3u) {
        case 1: return floor(v);
        case 2: return ceil(v);
        case 3: return trunc(v);
        default: return rint(v);
    }
}

static inline void fxam_op(Ctx *c) {
    uint32_t cls = 0;
    int empty = !(c->ftag & (1u << c->ftop));
    double v = *fr(c, 0);
    uint64_t b = dbits(v);
    int sign = (int)(b >> 63);
    if (empty) cls = 5;                         /* empty: 101 */
    else if (v != v) cls = 1;                   /* NaN: 001 */
    else if ((b & 0x7fffffffffffffffull) == 0) cls = 4; /* zero: 100 */
    else if ((b & 0x7ff0000000000000ull) == 0x7ff0000000000000ull) cls = 3; /* inf: 011 */
    else if ((b & 0x7ff0000000000000ull) == 0) cls = 6; /* denormal: 110 */
    else cls = 2;                               /* normal: 010 */
    c->fsw &= ~(FC3 | FC2 | FC0 | 0x0200u);
    if (cls & 4u) c->fsw |= FC3;
    if (cls & 2u) c->fsw |= FC2;
    if (cls & 1u) c->fsw |= FC0;
    if (sign) c->fsw |= 0x0200u;
}

static inline double fprem_val(Ctx *c, double a, double b, int ieee) {
    double r = b == 0.0 ? findef() : (ieee ? remainder(a, b) : fmod(a, b));
    if (b == 0.0 || a != a || b != b) { c->fsw |= FIE; r = findef(); }
    c->fsw &= ~(FC3 | FC2 | FC0);
    if (r == 0.0) c->fsw |= FC3; /* quotient low bit parity approximation */
    return r;
}

static inline void fprem_op(Ctx *c, int ieee) {
    *fr(c, 0) = fprem_val(c, *fr(c, 0), *fr(c, 1), ieee);
}

static inline double fscale_val(Ctx *c, double a, double b) {
    c->fsw &= ~0x0200u; /* C1 rounded up approximation */
    return scalbn(a, (int)b);
}

static inline void fscale_op(Ctx *c) {
    *fr(c, 0) = fscale_val(c, *fr(c, 0), *fr(c, 1));
}

static inline int64_t fist(Ctx *c, double v, int bits, int trunc_mode) {
    double r = trunc_mode ? trunc(v) : frnd(c, v);
    if (bits == 16) return (int16_t)r;
    if (bits == 32) return (int32_t)r;
    return (int64_t)r;
}


/* ---- MMX ----------------------------------------------------------------
 * MM0-7 alias the x87 physical registers. As on the CPU, every MMX instruction
 * but EMMS sets TOP = 0 and marks all eight registers in use; writing MMn
 * leaves physical register n holding a NaN to x87 code (its exponent becomes all
 * ones). EMMS marks them all empty. The x87 registers here are doubles, so a
 * value written by x87 code and read back as MMX (or the reverse) is not
 * bit-exact; programs keep the two apart with EMMS, as Intel requires. */
static inline void mmx_enter(Ctx *c) { c->ftop = 0; c->ftag = 0xffu; }
static inline void mmx_emms(Ctx *c) { c->ftag = 0; }
static inline void mmx_set(Ctx *c, int r, uint64_t v) { mmx_enter(c); c->mm[r] = v; c->st[r] = NAN; }

#define MX_MASK(bits) (~0ull >> (64 - (bits)))
#define MX_LANE(v, i, bits) ((uint64_t)(v) >> ((i) * (bits)) & MX_MASK(bits))
#define MX_DEF2(name, bits, T, expr)                                                   \
    static inline uint64_t name(uint64_t a, uint64_t b) {                              \
        uint64_t r = 0;                                                                \
        for (int i = 0; i < 64 / (bits); ++i) {                                        \
            T x = (T)MX_LANE(a, i, bits), y = (T)MX_LANE(b, i, bits);                  \
            uint64_t v = (uint64_t)(expr);                                             \
            r |= (v & MX_MASK(bits)) << (i * (bits)); \
        }                                                                              \
        return r;                                                                      \
    }
static inline int64_t mx_sat(int64_t v, int64_t lo, int64_t hi) { return v < lo ? lo : v > hi ? hi : v; }

MX_DEF2(mx_paddb, 8, uint8_t, x + y)
MX_DEF2(mx_paddw, 16, uint16_t, x + y)
MX_DEF2(mx_paddd, 32, uint32_t, x + y)
MX_DEF2(mx_paddq, 64, uint64_t, x + y)
MX_DEF2(mx_psubb, 8, uint8_t, x - y)
MX_DEF2(mx_psubw, 16, uint16_t, x - y)
MX_DEF2(mx_psubd, 32, uint32_t, x - y)
MX_DEF2(mx_psubq, 64, uint64_t, x - y)
MX_DEF2(mx_paddsb, 8, int8_t, mx_sat((int64_t)x + y, -128, 127))
MX_DEF2(mx_paddsw, 16, int16_t, mx_sat((int64_t)x + y, -32768, 32767))
MX_DEF2(mx_paddusb, 8, uint8_t, mx_sat((int64_t)x + y, 0, 255))
MX_DEF2(mx_paddusw, 16, uint16_t, mx_sat((int64_t)x + y, 0, 65535))
MX_DEF2(mx_psubsb, 8, int8_t, mx_sat((int64_t)x - y, -128, 127))
MX_DEF2(mx_psubsw, 16, int16_t, mx_sat((int64_t)x - y, -32768, 32767))
MX_DEF2(mx_psubusb, 8, uint8_t, mx_sat((int64_t)x - y, 0, 255))
MX_DEF2(mx_psubusw, 16, uint16_t, mx_sat((int64_t)x - y, 0, 65535))
MX_DEF2(mx_pcmpeqb, 8, uint8_t, x == y ? 0xffu : 0u)
MX_DEF2(mx_pcmpeqw, 16, uint16_t, x == y ? 0xffffu : 0u)
MX_DEF2(mx_pcmpeqd, 32, uint32_t, x == y ? 0xffffffffu : 0u)
MX_DEF2(mx_pcmpgtb, 8, int8_t, x > y ? 0xffu : 0u)
MX_DEF2(mx_pcmpgtw, 16, int16_t, x > y ? 0xffffu : 0u)
MX_DEF2(mx_pcmpgtd, 32, int32_t, x > y ? 0xffffffffu : 0u)
MX_DEF2(mx_pmullw, 16, int16_t, (int32_t)x * y)
MX_DEF2(mx_pmulhw, 16, int16_t, ((int32_t)x * y) >> 16)

static inline uint64_t mx_pand(uint64_t a, uint64_t b) { return a & b; }
static inline uint64_t mx_pandn(uint64_t a, uint64_t b) { return ~a & b; }
static inline uint64_t mx_por(uint64_t a, uint64_t b) { return a | b; }
static inline uint64_t mx_pxor(uint64_t a, uint64_t b) { return a ^ b; }
static inline uint64_t mx_pmaddwd(uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 2; ++i) {
        int32_t s = (int32_t)(int16_t)MX_LANE(a, 2 * i, 16) * (int16_t)MX_LANE(b, 2 * i, 16) +
                    (int32_t)(int16_t)MX_LANE(a, 2 * i + 1, 16) * (int16_t)MX_LANE(b, 2 * i + 1, 16);
        r |= (uint64_t)(uint32_t)s << (32 * i);
    }
    return r;
}

/* Shifts: the count is the whole 64-bit operand; past the lane width logical
 * shifts give 0 and arithmetic shifts fill with the sign. */
#define MX_SHIFT(name, bits, T, op, wide)                                              \
    static inline uint64_t name(uint64_t a, uint64_t n) {                              \
        uint64_t r = 0;                                                                \
        for (int i = 0; i < 64 / (bits); ++i) {                                        \
            T x = (T)MX_LANE(a, i, bits);                                              \
            uint64_t v = n >= (bits) ? (uint64_t)(wide) : (uint64_t)(T)(x op (int)n);  \
            r |= (v & MX_MASK(bits)) << (i * (bits)); \
        }                                                                              \
        return r;                                                                      \
    }
MX_SHIFT(mx_psllw, 16, uint16_t, <<, 0)
MX_SHIFT(mx_pslld, 32, uint32_t, <<, 0)
MX_SHIFT(mx_psllq, 64, uint64_t, <<, 0)
MX_SHIFT(mx_psrlw, 16, uint16_t, >>, 0)
MX_SHIFT(mx_psrld, 32, uint32_t, >>, 0)
MX_SHIFT(mx_psrlq, 64, uint64_t, >>, 0)
MX_SHIFT(mx_psraw, 16, int16_t, >>, x < 0 ? -1 : 0)
MX_SHIFT(mx_psrad, 32, int32_t, >>, x < 0 ? -1 : 0)

/* Unpacks interleave the low (or high) halves of a and b, a's lane first. */
#define MX_UNPACK(name, bits, high)                                                    \
    static inline uint64_t name(uint64_t a, uint64_t b) {                              \
        uint64_t r = 0;                                                                \
        const int half = 32 / (bits), base = (high) ? half : 0;                        \
        for (int i = 0; i < half; ++i) {                                               \
            r |= MX_LANE(a, base + i, bits) << ((2 * i) * (bits));                     \
            r |= MX_LANE(b, base + i, bits) << ((2 * i + 1) * (bits));                 \
        }                                                                              \
        return r;                                                                      \
    }
MX_UNPACK(mx_punpcklbw, 8, 0)
MX_UNPACK(mx_punpcklwd, 16, 0)
MX_UNPACK(mx_punpckldq, 32, 0)
MX_UNPACK(mx_punpckhbw, 8, 1)
MX_UNPACK(mx_punpckhwd, 16, 1)
MX_UNPACK(mx_punpckhdq, 32, 1)

/* Packs narrow a's lanes then b's, saturating. */
static inline uint64_t mx_packsswb(uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 8; ++i) {
        int16_t v = (int16_t)MX_LANE(i < 4 ? a : b, i & 3, 16);
        r |= (uint64_t)(uint8_t)mx_sat(v, -128, 127) << (8 * i);
    }
    return r;
}
static inline uint64_t mx_packuswb(uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 8; ++i) {
        int16_t v = (int16_t)MX_LANE(i < 4 ? a : b, i & 3, 16);
        r |= (uint64_t)(uint8_t)mx_sat(v, 0, 255) << (8 * i);
    }
    return r;
}
static inline uint64_t mx_packssdw(uint64_t a, uint64_t b) {
    uint64_t r = 0;
    for (int i = 0; i < 4; ++i) {
        int32_t v = (int32_t)MX_LANE(i < 2 ? a : b, i & 1, 32);
        r |= (uint64_t)(uint16_t)mx_sat(v, -32768, 32767) << (16 * i);
    }
    return r;
}
