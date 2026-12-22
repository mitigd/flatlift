/* Minimal in-guest CRT functions for Wine PE32 DLLs built with -nostdlib. */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef uint16_t wchar16_t;

void *__cdecl memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst; const uint8_t *s = (const uint8_t *)src;
    while (n--) *d++ = *s++;
    return dst;
}

void *__cdecl memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst; const uint8_t *s = (const uint8_t *)src;
    if (d < s) { while (n--) *d++ = *s++; }
    else if (d > s) { d += n; s += n; while (n--) *--d = *--s; }
    return dst;
}

void *__cdecl memset(void *dst, int v, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    while (n--) *d++ = (uint8_t)v;
    return dst;
}

int __cdecl memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *x = (const uint8_t *)a, *y = (const uint8_t *)b;
    while (n--) { if (*x != *y) return (int)*x - (int)*y; x++; y++; }
    return 0;
}

int __cdecl tolower(int c) { return (c >= 'A' && c <= 'Z') ? (c + 32) : c; }
int __cdecl islower(int c) { return c >= 'a' && c <= 'z'; }
int __cdecl isalpha(int c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }
int __cdecl isalnum(int c) { return isalpha(c) || (c >= '0' && c <= '9'); }
int __cdecl isxdigit(int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int __cdecl iswalnum(uint16_t c) { return c < 128 && isalnum(c); }
uint16_t __cdecl towupper(uint16_t c) { return (c >= 'a' && c <= 'z') ? (uint16_t)(c - 32) : c; }
static uint16_t towlower16(uint16_t c) { return (c >= 'A' && c <= 'Z') ? (uint16_t)(c + 32) : c; }

size_t __cdecl strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
size_t __cdecl strnlen(const char *s, size_t m) { size_t n = 0; while (n < m && s[n]) n++; return n; }
char *__cdecl strcpy(char *d, const char *s) { char *r = d; while ((*d++ = *s++)) {} return r; }
char *__cdecl strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
int __cdecl strcmp(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return (unsigned char)*a - (unsigned char)*b; }
int __cdecl strncmp(const char *a, const char *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    return n ? ((unsigned char)*a - (unsigned char)*b) : 0;
}
int __cdecl _strnicmp(const char *a, const char *b, size_t n) {
    while (n && *a && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; n--; }
    return n ? (tolower((unsigned char)*a) - tolower((unsigned char)*b)) : 0;
}
char *__cdecl strchr(const char *s, int c) {
    for (; *s; s++) if (*s == (char)c) return (char *)s;
    return c == 0 ? (char *)s : (char *)0;
}
char *__cdecl strrchr(const char *s, int c) {
    const char *last = 0;
    for (; *s; s++) if (*s == (char)c) last = s;
    return c == 0 ? (char *)s : (char *)last;
}
char *__cdecl strpbrk(const char *s, const char *acc) {
    for (; *s; s++) if (strchr(acc, *s)) return (char *)s;
    return 0;
}

long __cdecl strtol(const char *s, char **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') base = 8;
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    long v = 0;
    while (*s) {
        int d = (*s >= '0' && *s <= '9') ? (*s - '0')
              : (*s >= 'a' && *s <= 'z') ? (*s - 'a' + 10)
              : (*s >= 'A' && *s <= 'Z') ? (*s - 'A' + 10) : 99;
        if (d >= base) break;
        v = v * base + d;
        s++;
    }
    if (end) *end = (char *)s;
    return neg ? -v : v;
}

size_t __cdecl wcslen(const wchar16_t *s) { size_t n = 0; while (s[n]) n++; return n; }
size_t __cdecl wcsnlen(const wchar16_t *s, size_t m) { size_t n = 0; while (n < m && s[n]) n++; return n; }
wchar16_t *__cdecl wcscpy(wchar16_t *d, const wchar16_t *s) { wchar16_t *r = d; while ((*d++ = *s++)) {} return r; }
wchar16_t *__cdecl wcscat(wchar16_t *d, const wchar16_t *s) { wcscpy(d + wcslen(d), s); return d; }
int __cdecl wcscmp(const wchar16_t *a, const wchar16_t *b) { while (*a && *a == *b) { a++; b++; } return (int)*a - (int)*b; }
int __cdecl wcsncmp(const wchar16_t *a, const wchar16_t *b, size_t n) {
    while (n && *a && *a == *b) { a++; b++; n--; }
    return n ? ((int)*a - (int)*b) : 0;
}
int __cdecl _wcsicmp(const wchar16_t *a, const wchar16_t *b) {
    while (*a && towlower16(*a) == towlower16(*b)) { a++; b++; }
    return (int)towlower16(*a) - (int)towlower16(*b);
}
int __cdecl _wcsnicmp(const wchar16_t *a, const wchar16_t *b, size_t n) {
    while (n && *a && towlower16(*a) == towlower16(*b)) { a++; b++; n--; }
    return n ? ((int)towlower16(*a) - (int)towlower16(*b)) : 0;
}
wchar16_t *__cdecl _wcslwr(wchar16_t *s) { for (wchar16_t *p = s; *p; ++p) *p = towlower16(*p); return s; }
wchar16_t *__cdecl wcschr(const wchar16_t *s, wchar16_t c) {
    for (; *s; s++) if (*s == c) return (wchar16_t *)s;
    return c == 0 ? (wchar16_t *)s : (wchar16_t *)0;
}
wchar16_t *__cdecl wcsrchr(const wchar16_t *s, wchar16_t c) {
    const wchar16_t *last = 0;
    for (; *s; s++) if (*s == c) last = s;
    return c == 0 ? (wchar16_t *)s : (wchar16_t *)last;
}
size_t __cdecl wcscspn(const wchar16_t *s, const wchar16_t *rej) {
    size_t n = 0;
    while (s[n] && !wcschr(rej, s[n])) n++;
    return n;
}
size_t __cdecl wcsspn(const wchar16_t *s, const wchar16_t *acc) {
    size_t n = 0;
    while (s[n] && wcschr(acc, s[n])) n++;
    return n;
}
wchar16_t *__cdecl wcspbrk(const wchar16_t *s, const wchar16_t *acc) {
    for (; *s; s++) if (wcschr(acc, *s)) return (wchar16_t *)s;
    return 0;
}
wchar16_t *__cdecl wcsstr(const wchar16_t *h, const wchar16_t *n) {
    if (!*n) return (wchar16_t *)h;
    size_t nl = wcslen(n);
    for (; *h; h++) if (!wcsncmp(h, n, nl)) return (wchar16_t *)h;
    return 0;
}
unsigned long __cdecl wcstoul(const wchar16_t *s, wchar16_t **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    if (base == 0) {
        if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { base = 16; s += 2; }
        else if (s[0] == '0') base = 8;
        else base = 10;
    } else if (base == 16 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    unsigned long v = 0;
    while (*s) {
        int d = (*s >= '0' && *s <= '9') ? (*s - '0')
              : (*s >= 'a' && *s <= 'z') ? (*s - 'a' + 10)
              : (*s >= 'A' && *s <= 'Z') ? (*s - 'A' + 10) : 99;
        if (d >= base) break;
        v = v * (unsigned long)base + (unsigned long)d;
        s++;
    }
    if (end) *end = (wchar16_t *)s;
    return v;
}
long __cdecl wcstol(const wchar16_t *s, wchar16_t **end, int base) {
    while (*s == ' ' || *s == '\t') s++;
    int neg = 0;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    long v = (long)wcstoul(s, end, base);
    return neg ? -v : v;
}

int __cdecl __stdio_common_vsprintf(uint64_t opt, char *buf, size_t cap, const char *fmt, void *loc, va_list ap) {
    (void)opt; (void)loc; (void)ap;
    if (!buf || cap == 0) return 0;
    size_t n = strnlen(fmt ? fmt : "", cap - 1);
    memcpy(buf, fmt ? fmt : "", n);
    buf[n] = 0;
    return (int)n;
}

int __cdecl __stdio_common_vswprintf(uint64_t opt, wchar16_t *buf, size_t cap, const wchar16_t *fmt, void *loc, va_list ap) {
    (void)opt; (void)loc; (void)ap;
    if (!buf || cap == 0) return 0;
    size_t n = wcsnlen(fmt ? fmt : (const wchar16_t *)L"", cap - 1);
    memcpy(buf, fmt ? fmt : (const wchar16_t *)L"", n * 2);
    buf[n] = 0;
    return (int)n;
}

extern void *__cdecl malloc(uint32_t sz);
static int g_errno_val = 0;
int *__cdecl _errno(void) { return &g_errno_val; }
void __cdecl _assert(const char *e, const char *f, unsigned l) { (void)e; (void)f; (void)l; }
char *__cdecl strerror(int e) { (void)e; return (char *)"error"; }
char *__cdecl _strdup(const char *s) {
    if (!s) return 0;
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc((uint32_t)n);
    if (p) memcpy(p, s, n);
    return p;
}
wchar16_t *__cdecl _wcsdup(const wchar16_t *s) {
    if (!s) return 0;
    size_t n = (wcslen(s) + 1) * 2;
    wchar16_t *p = (wchar16_t *)malloc((uint32_t)n);
    if (p) memcpy(p, s, n);
    return p;
}

wchar16_t *__cdecl _wcsupr(wchar16_t *s) { for (wchar16_t *p = s; *p; ++p) *p = towupper(*p); return s; }

static void swap_bytes(unsigned char *a, unsigned char *b, size_t n) {
    while (n--) { unsigned char t = *a; *a++ = *b; *b++ = t; }
}

/* Insertion sort: stable, no recursion, adequate for the small arrays Wine DLLs sort. */
void __cdecl qsort(void *base, size_t n, size_t sz, int (__cdecl *cmp)(const void *, const void *)) {
    unsigned char *b = (unsigned char *)base;
    for (size_t i = 1; i < n; ++i)
        for (size_t j = i; j > 0 && cmp(b + (j - 1) * sz, b + j * sz) > 0; --j)
            swap_bytes(b + (j - 1) * sz, b + j * sz, sz);
}

void *__cdecl bsearch(const void *key, const void *base, size_t n, size_t sz,
                      int (__cdecl *cmp)(const void *, const void *)) {
    const unsigned char *b = (const unsigned char *)base;
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int r = cmp(key, b + mid * sz);
        if (r == 0) return (void *)(b + mid * sz);
        if (r < 0) hi = mid; else lo = mid + 1;
    }
    return 0;
}

/* Wide scanf for the integer parsing Wine DLLs do (e.g. L"VID_%04X&PID_%04X"):
 * literal text, whitespace, %%, and %[width]{d,u,x,X} into 32-bit ints.
 * Any other conversion returns EOF (-1) rather than a guessed result. */
int __cdecl __stdio_common_vswscanf(uint64_t opt, const wchar16_t *in, size_t len,
                                    const wchar16_t *fmt, void *loc, va_list ap) {
    (void)opt; (void)loc;
    const wchar16_t *s = in, *end = (len == (size_t)-1) ? 0 : in + len;
    int count = 0;
#define AT_END(p) ((end && (p) >= end) || !*(p))
    while (*fmt) {
        if (*fmt == ' ' || *fmt == '\t' || *fmt == '\n') {
            while (!AT_END(s) && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
            fmt++;
            continue;
        }
        if (*fmt != '%' || fmt[1] == '%') {
            wchar16_t want = *fmt;
            fmt += (*fmt == '%') ? 2 : 1;
            if (AT_END(s)) return count ? count : -1;
            if (*s != want) return count;
            s++;
            continue;
        }
        fmt++;
        size_t width = 0;
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (size_t)(*fmt++ - '0');
        if (!width) width = (size_t)-1;
        wchar16_t conv = *fmt++;
        int base, sign = 0;
        if (conv == 'x' || conv == 'X') base = 16;
        else if (conv == 'd') { base = 10; sign = 1; }
        else if (conv == 'u') base = 10;
        else return -1;
        while (!AT_END(s) && (*s == ' ' || *s == '\t' || *s == '\n')) s++;
        if (AT_END(s)) return count ? count : -1;
        int neg = 0;
        if (sign && width && (*s == '-' || *s == '+')) { neg = *s == '-'; s++; width--; }
        uint32_t v = 0;
        size_t digits = 0;
        while (width && !AT_END(s)) {
            wchar16_t ch = *s;
            int d = (ch >= '0' && ch <= '9') ? ch - '0'
                  : (base == 16 && ch >= 'a' && ch <= 'f') ? ch - 'a' + 10
                  : (base == 16 && ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
            if (d < 0) break;
            v = v * (uint32_t)base + (uint32_t)d;
            s++; width--; digits++;
        }
        if (!digits) return count;
        *va_arg(ap, uint32_t *) = neg ? (uint32_t)-(int32_t)v : v;
        count++;
    }
#undef AT_END
    return count;
}

/* libm on x87 (the DLLs are built with -mno-sse, and flatlift lifts these opcodes). */
double __cdecl sqrt(double x) { double r; __asm__("fsqrt" : "=t"(r) : "0"(x)); return r; }
double __cdecl sin(double x) { double r; __asm__("fsin" : "=t"(r) : "0"(x)); return r; }
double __cdecl cos(double x) { double r; __asm__("fcos" : "=t"(r) : "0"(x)); return r; }
double __cdecl atan2(double y, double x) {
    double r;
    __asm__("fpatan" : "=t"(r) : "0"(x), "u"(y) : "st(1)");
    return r;
}
/* Round half away from zero. Values with |x| >= 2^52 are already integers. */
double __cdecl round(double x) {
    double ax = x < 0 ? -x : x;
    if (!(ax < 4503599627370496.0)) return x;
    double t = (double)(int64_t)x;
    double d = x - t;
    if (d >= 0.5) t += 1.0; else if (d <= -0.5) t -= 1.0;
    return t;
}
