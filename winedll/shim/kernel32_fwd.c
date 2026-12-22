/* Forwarder thunks for kernel32.dll -> ntdll.dll / kernelbase.dll */
#include <stdint.h>

__declspec(dllimport) uint32_t __stdcall RtlEnterCriticalSection(void *cs);
__declspec(dllimport) uint32_t __stdcall RtlLeaveCriticalSection(void *cs);
__declspec(dllimport) uint32_t __stdcall RtlDeleteCriticalSection(void *cs);
__declspec(dllimport) void *__stdcall RtlAllocateHeap(void *h, uint32_t f, uint32_t sz);
__declspec(dllimport) int __stdcall RtlFreeHeap(void *h, uint32_t f, void *p);
__declspec(dllimport) void *__stdcall RtlReAllocateHeap(void *h, uint32_t f, void *p, uint32_t sz);
__declspec(dllimport) uint32_t __stdcall RtlSizeHeap(void *h, uint32_t f, const void *p);
__declspec(dllimport) uint32_t __stdcall NtQueryPerformanceCounter(void *ctr, void *freq);
__declspec(dllimport) uint32_t __stdcall NtTerminateProcess(void *h, uint32_t code);

__declspec(dllexport) void __stdcall EnterCriticalSection(void *cs) { RtlEnterCriticalSection(cs); }
__declspec(dllexport) void __stdcall LeaveCriticalSection(void *cs) { RtlLeaveCriticalSection(cs); }
__declspec(dllexport) void __stdcall DeleteCriticalSection(void *cs) { RtlDeleteCriticalSection(cs); }
__declspec(dllexport) void __stdcall WakeConditionVariable(void *cv) { (void)cv; }
__declspec(dllexport) void *__stdcall HeapAlloc(void *h, uint32_t f, uint32_t sz) { return RtlAllocateHeap(h, f, sz); }
__declspec(dllexport) int __stdcall HeapFree(void *h, uint32_t f, void *p) { return RtlFreeHeap(h, f, p); }
__declspec(dllexport) void *__stdcall HeapReAlloc(void *h, uint32_t f, void *p, uint32_t sz) { return RtlReAllocateHeap(h, f, p, sz); }
__declspec(dllexport) uint32_t __stdcall HeapSize(void *h, uint32_t f, const void *p) { return RtlSizeHeap(h, f, p); }
__declspec(dllexport) int __stdcall QueryPerformanceCounter(void *ctr) { return NtQueryPerformanceCounter(ctr, (void *)0) == 0; }
__declspec(dllexport) int __stdcall QueryPerformanceFrequency(void *freq) { uint64_t tmp; return NtQueryPerformanceCounter(&tmp, freq) == 0; }
__declspec(dllexport) void __stdcall ExitThread(uint32_t code) { NtTerminateProcess((void *)0xffffffffu, code); }
__declspec(dllexport) void __stdcall RaiseException(uint32_t code, uint32_t flags, uint32_t nargs, const void *args) {
    (void)code; (void)flags; (void)nargs; (void)args;
}

/* Forwarded exports that Wine's msvcrt imports with stdcall decoration. */
__declspec(dllimport) uint32_t __stdcall RtlInitializeCriticalSection(void *cs);
__declspec(dllimport) uint32_t __stdcall RtlTryEnterCriticalSection(void *cs);
__declspec(dllimport) void *__stdcall RtlInterlockedPushEntrySList(void *head, void *entry);
__declspec(dllimport) void *__stdcall RtlInterlockedFlushSList(void *head);
__declspec(dllimport) void __stdcall TpSetTimer(void *timer, void *due, uint32_t period, uint32_t window);
__declspec(dllimport) void __stdcall TpWaitForTimer(void *timer, int cancel);
__declspec(dllimport) void __stdcall TpReleaseTimer(void *timer);
__declspec(dllimport) void __stdcall TpPostWork(void *work);
__declspec(dllimport) void __stdcall TpReleaseWork(void *work);
__declspec(dllimport) int __stdcall FreeEnvironmentStringsW(void *env);

__declspec(dllexport) void __stdcall InitializeCriticalSection(void *cs) { RtlInitializeCriticalSection(cs); }
__declspec(dllexport) int __stdcall TryEnterCriticalSection(void *cs) { return RtlTryEnterCriticalSection(cs) != 0; }
__declspec(dllexport) void *__stdcall InterlockedPushEntrySList(void *h, void *e) { return RtlInterlockedPushEntrySList(h, e); }
__declspec(dllexport) void *__stdcall InterlockedFlushSList(void *h) { return RtlInterlockedFlushSList(h); }
__declspec(dllexport) void __stdcall SetThreadpoolTimer(void *t, void *due, uint32_t p, uint32_t w) { TpSetTimer(t, due, p, w); }
__declspec(dllexport) void __stdcall WaitForThreadpoolTimerCallbacks(void *t, int cancel) { TpWaitForTimer(t, cancel); }
__declspec(dllexport) void __stdcall CloseThreadpoolTimer(void *t) { TpReleaseTimer(t); }
__declspec(dllexport) void __stdcall SubmitThreadpoolWork(void *w) { TpPostWork(w); }
__declspec(dllexport) void __stdcall CloseThreadpoolWork(void *w) { TpReleaseWork(w); }
__declspec(dllexport) int __stdcall FreeEnvironmentStringsA(void *env) { return FreeEnvironmentStringsW(env); }
