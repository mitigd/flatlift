/* DLL self-registration exports required by dsound.def (not used by games). */
#include <stdint.h>
uint32_t __stdcall DllCanUnloadNow(void) { return 1; /* S_FALSE */ }
uint32_t __stdcall DllRegisterServer(void) { return 0; /* S_OK */ }
uint32_t __stdcall DllUnregisterServer(void) { return 0; /* S_OK */ }
void _pei386_runtime_relocator(void) {}
