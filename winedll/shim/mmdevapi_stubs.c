/* Exports and imports mmdevapi.dll needs that flatlift does not otherwise supply. */
#include <stdint.h>
#include <string.h>

/* COM self-registration exports required by mmdevapi.def. Wine generates these
 * from mmdevapi_classes.idl; flatlift registers no COM servers (winmm calls
 * mmdevapi's DllGetClassObject directly). */
uint32_t __stdcall DllCanUnloadNow(void) { return 1; /* S_FALSE */ }
uint32_t __stdcall DllRegisterServer(void) { return 0; /* S_OK */ }
uint32_t __stdcall DllUnregisterServer(void) { return 0; /* S_OK */ }

__declspec(dllimport) uint32_t __stdcall RtlInitializeCriticalSection(void *cs);
__declspec(dllimport) void *__stdcall CoTaskMemAlloc(uint32_t size);

/* kernel32 exports InitializeCriticalSection only as a forwarder to ntdll, which
 * gives no stdcall-decorated import; call ntdll's directly. */
static void __stdcall init_cs(void *cs) { RtlInitializeCriticalSection(cs); }
void *imp_InitializeCriticalSection __asm__("__imp__InitializeCriticalSection@4") = (void *)init_cs;

/* oleaut32 is not supplied. mmdevapi's one BSTR is a device property string; it
 * is freed through PropVariantClear, a no-op here, so task memory will do. */
static uint16_t *__stdcall sys_alloc_string(const uint16_t *s) {
    uint32_t n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    uint8_t *p = CoTaskMemAlloc(4 + (n + 1) * 2);
    if (!p) return 0;
    *(uint32_t *)p = n * 2; /* BSTR byte length precedes the characters */
    memcpy(p + 4, s, (n + 1) * 2);
    return (uint16_t *)(p + 4);
}
void *imp_SysAllocString __asm__("__imp__SysAllocString@4") = (void *)sys_alloc_string;

/* CoCreateFreeThreadedMarshaler: mmdevapi only forwards IMarshal queries to the
 * object and releases it. Nothing is marshalled across apartments here, so hand
 * out an IUnknown that implements no other interface. */
typedef struct { const void *vtbl; } Unk;
static uint32_t __stdcall unk_query(Unk *u, const void *iid, void **out) {
    (void)u; (void)iid;
    if (out) *out = 0;
    return 0x80004002u; /* E_NOINTERFACE */
}
static uint32_t __stdcall unk_addref(Unk *u) { (void)u; return 1; }
static uint32_t __stdcall unk_release(Unk *u) { (void)u; return 1; }
static const void *const unk_vtbl[] = {(void *)unk_query, (void *)unk_addref, (void *)unk_release};
static Unk g_marshaler = {unk_vtbl};
static uint32_t __stdcall create_ft_marshaler(void *outer, void **out) {
    (void)outer;
    if (!out) return 0x80004003u; /* E_POINTER */
    *out = &g_marshaler;
    return 0;
}
void *imp_CoCreateFreeThreadedMarshaler __asm__("__imp__CoCreateFreeThreadedMarshaler@8") = (void *)create_ft_marshaler;
