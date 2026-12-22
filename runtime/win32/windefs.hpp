/* Windows types and constants for C++ host DLLs, sized for the 32-bit guest ABI.
 * Values follow the Windows SDK (cross-checked against third_party/wine/include). */
#pragma once
#include <cstdint>

typedef int32_t  LONG;
typedef uint32_t ULONG, DWORD, UINT, COLORREF;
typedef uint16_t WORD;
typedef uint8_t  BYTE;
typedef int32_t  BOOL, INT;
typedef void* HWND;
typedef uint32_t HDC, HANDLE;

#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif

struct RECT { LONG left, top, right, bottom; };
struct POINT { LONG x, y; };
struct SIZE { LONG cx, cy; };
struct RGBQUAD { BYTE rgbBlue, rgbGreen, rgbRed, rgbReserved; };

#define CLR_INVALID             0xFFFFFFFFu
#define ERROR_INVALID_HANDLE    6
#define ERROR_INVALID_PARAMETER 87
#define ERROR_CLASS_DOES_NOT_EXIST 1411
