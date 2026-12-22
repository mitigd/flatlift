// user32's wsprintfA/W and wvsprintfA/W on the guest formatting engine
// (ntdll/GuestPrintf.h). Included into User32.cpp.

#include "user32_internal.hpp"
#include "GuestPrintf.h"

namespace User32 {
using guestprintf::FormatGuestPrintf;
using guestprintf::FormatGuestPrintfA;
using guestprintf::ReadGuestU16;
using guestprintf::WriteGuestU16;

int My_wsprintfA(uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5, uint32_t p6, uint32_t p7, uint32_t p8, uint32_t p9, uint32_t p10, uint32_t p11) {
    uint32_t esp;
    esp = guest::stack_pointer();
    // cdecl: [ESP+0]=RetAddr [ESP+4]=buffer [ESP+8]=format [ESP+12]=arg1
    std::string output = FormatGuestPrintfA(guest::read_string(reinterpret_cast<const char*>(p1)), esp + 12, true);
    // wsprintf output is capped at 1024 characters including the terminator.
    if (output.size() > 1023) output.resize(1023);
    if (uint8_t* bufPtr = guest::ptr(p0)) memcpy(bufPtr, output.c_str(), output.size() + 1);
    return (int)output.size();
}

int My_wsprintfW(uint32_t p0, uint32_t p1, uint32_t p2, uint32_t p3, uint32_t p4, uint32_t p5, uint32_t p6, uint32_t p7, uint32_t p8, uint32_t p9, uint32_t p10, uint32_t p11) {
    uint32_t esp;
    esp = guest::stack_pointer();
    // cdecl: [ESP+0]=RetAddr [ESP+4]=buffer [ESP+8]=format [ESP+12]=arg1
    std::u16string out = FormatGuestPrintf(ReadGuestU16(p1), esp + 12, true, true);
    if (out.size() > 1023) out.resize(1023);
    WriteGuestU16(p0, out, SIZE_MAX);
    return (int)out.size();
}

int My_wvsprintfA(char* lpOut, const char* lpFmt, void* argList) {
    if (!lpOut || !lpFmt) return 0;
    std::string output = FormatGuestPrintfA(guest::read_string(lpFmt), (uint32_t)(uintptr_t)argList, true);
    // wvsprintf output is capped at 1024 characters including the terminator.
    if (output.size() > 1023) output.resize(1023);
    if (uint8_t* bufPtr = guest::ptr((uintptr_t)lpOut)) memcpy(bufPtr, output.c_str(), output.size() + 1);
    return (int)output.size();
}

int My_wvsprintfW(wchar_t* lpOut, const wchar_t* lpFmt, void* argList) {
    if (!lpOut || !lpFmt) return 0;
    std::u16string fmt = ReadGuestU16((uint32_t)(uintptr_t)lpFmt);
    std::u16string out = FormatGuestPrintf(fmt, (uint32_t)(uintptr_t)argList, true, true);
    // wvsprintf output is capped at 1024 characters including the terminator.
    if (out.size() > 1023) out.resize(1023);
    WriteGuestU16((uint32_t)(uintptr_t)lpOut, out, SIZE_MAX);
    return (int)out.size();
}
} // namespace User32
