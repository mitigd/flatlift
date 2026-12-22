/* Fallback COM GUIDs in their own archive member so DLLs defining INITGUID don't collide. */
#include <stdint.h>
typedef struct { uint32_t d1; uint16_t d2, d3; uint8_t d4[8]; } GuidLocal;
const GuidLocal IID_IUnknown = {0x00000000, 0x0000, 0x0000, {0xc0,0,0,0,0,0,0,0x46}};
