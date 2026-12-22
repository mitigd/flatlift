/* WinMM's joystick.c references DirectInput8Create; flatlift does not need
 * WinMM's DirectInput-backed joystick enumeration, so keep that import stub
 * out of the shared shim now that dinput8.dll provides the real export. */
#include <stdint.h>

uint32_t __stdcall DirectInput8Create(void *a, uint32_t b, void *c, void *d, void *e) {
    (void)a; (void)b; (void)c; (void)d; (void)e;
    return 0x80004001u;
}
