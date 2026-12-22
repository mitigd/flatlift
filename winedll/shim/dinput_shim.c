/* dinput.dll pieces not taken from Wine's dlls/dinput.
 * - GUIDs that dxguid.c does not define.
 * - _configure_devices: Wine's config.c needs comctl32 and the IDD_CONFIGUREDEVICES
 *   dialog from dinput.rc, neither of which this build provides, so
 *   IDirectInput8::ConfigureDevices reports E_NOTIMPL instead of showing a dialog. */
#include <stdint.h>
typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } GuidLocal;
const GuidLocal GUID_NULL = {0, 0, 0, {0,0,0,0,0,0,0,0}};
const GuidLocal IID_IClassFactory = {0x00000001, 0x0000, 0x0000, {0xc0,0,0,0,0,0,0,0x46}};
const GuidLocal GUID_DEVCLASS_HIDCLASS = {0x745a17a0, 0x74d3, 0x11d0, {0xb6,0xfe,0x00,0xa0,0xc9,0x0f,0x57,0xda}};

int32_t _configure_devices(void *iface, void *callback, void *params, uint32_t flags, void *ref) {
    (void)iface; (void)callback; (void)params; (void)flags; (void)ref;
    return (int32_t)0x80004001; /* E_NOTIMPL */
}
