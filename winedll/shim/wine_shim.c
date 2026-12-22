/* In-guest Wine debug, SEH, and allocator shim for Wine PE32 DLLs built for flatlift. */
#include <stdarg.h>
#include <stdint.h>

__declspec(dllimport) void *__stdcall RtlAllocateHeap(void *h, uint32_t flags, uint32_t bytes);
__declspec(dllimport) void *__stdcall RtlReAllocateHeap(void *h, uint32_t flags, void *p, uint32_t bytes);
__declspec(dllimport) int   __stdcall RtlFreeHeap(void *h, uint32_t flags, void *ptr);

void *__cdecl malloc(uint32_t sz) { return RtlAllocateHeap((void *)0x00aa0001u, 0, sz); }
void *__cdecl calloc(uint32_t n, uint32_t sz) { return RtlAllocateHeap((void *)0x00aa0001u, 8, n * sz); }
void *__cdecl realloc(void *p, uint32_t sz) { return p ? RtlReAllocateHeap((void *)0x00aa0001u, 0, p, sz) : malloc(sz); }
void  __cdecl free(void *p) { if (p) RtlFreeHeap((void *)0x00aa0001u, 0, p); }

/* SEH / Wine runtime stubs */
int __cdecl __wine_exception_handler(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 1; }
int __cdecl __wine_exception_handler_all(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 1; }
int __cdecl __wine_exception_handler_page_fault(void *a, void *b, void *c, void *d) { (void)a; (void)b; (void)c; (void)d; return 1; }
int __cdecl __wine_setjmpex(void *buf, void *frame) { (void)buf; (void)frame; return 0; }

void __stdcall DbgBreakPoint(void) {}
void __stdcall RtlMapGenericMask(uint32_t *mask, const void *map) { (void)mask; (void)map; }
uint32_t __stdcall RtlUpcaseUnicodeString(void *dst, const void *src, uint8_t alloc) { (void)dst; (void)src; (void)alloc; return 0; }

char __stdcall RtlUpperChar(char ch) { return (ch >= 'a' && ch <= 'z') ? (char)(ch - 32) : ch; }

/* Optional multimedia delay-import stubs (until msacm32 is linked). */
uint32_t __stdcall acmStreamOpen(void *a, void *b, void *c, void *d, void *e, uint32_t f, uint32_t g, uint32_t h) { (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h; return 1u; }
uint32_t __stdcall acmStreamClose(void *a, uint32_t b) { (void)a;(void)b; return 0; }
uint32_t __stdcall acmStreamSize(void *a, uint32_t b, void *c, uint32_t d) { (void)a;(void)b;(void)c;(void)d; return 1u; }
uint32_t __stdcall acmStreamPrepareHeader(void *a, void *b, uint32_t c) { (void)a;(void)b;(void)c; return 1u; }
uint32_t __stdcall acmStreamUnprepareHeader(void *a, void *b, uint32_t c) { (void)a;(void)b;(void)c; return 0; }
uint32_t __stdcall acmStreamConvert(void *a, void *b, uint32_t c) { (void)a;(void)b;(void)c; return 1u; }

int __stdcall DllMainCRTStartup(void *inst, uint32_t reason, void *reserved) {
    (void)inst; (void)reason; (void)reserved;
    return 1;
}
