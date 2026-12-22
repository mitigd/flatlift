/* Core COM GUIDs needed by Wine's dsound that dxguid.c does not define. */
#include <stdint.h>
typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } GuidLocal;
const GuidLocal GUID_NULL = {0, 0, 0, {0,0,0,0,0,0,0,0}};
const GuidLocal IID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xc0,0,0,0,0,0,0,0x46}};
const GuidLocal IID_IClassFactory = {0x00000001, 0x0000, 0x0000, {0xc0,0,0,0,0,0,0,0x46}};
