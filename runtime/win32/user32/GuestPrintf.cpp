// Guest printf formatting (GuestPrintf.h) and ntdll's _vsnprintf family.
#include "GuestPrintf.h"

#include "user32_internal.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace User32 {
namespace guestprintf {

// Formats a printf-style string against guest arguments starting at argsAddr,
// using 32-bit MSVC argument sizes: int/long/pointer 4 bytes, double and
// __int64 8 bytes. In the wide family %s/%c take wide arguments and %S/%hs/%hc
// narrow ones; in the narrow family it is the reverse. Output is UTF-16 units.
std::u16string FormatGuestPrintf(const std::u16string& fmt, uint32_t argsAddr, bool wideFamily,
                                 bool userWsprintf) {
    std::u16string out;
    uint32_t cursor = argsAddr;
    auto next32 = [&]() { uint32_t v = guest::rd32(cursor); cursor += 4; return v; };
    auto next64 = [&]() { uint64_t lo = next32(); uint64_t hi = next32(); return lo | (hi << 32); };
    auto appendAscii = [&](const char* s) { while (*s) out += (char16_t)(unsigned char)*s++; };

    for (size_t i = 0; i < fmt.size(); i++) {
        if (fmt[i] != u'%') { out += fmt[i]; continue; }
        if (++i >= fmt.size()) break;
        if (fmt[i] == u'%') { out += u'%'; continue; }

        std::string flags;
        while (i < fmt.size() && (fmt[i] == u'-' || fmt[i] == u'+' || fmt[i] == u' ' || fmt[i] == u'#' || fmt[i] == u'0'))
            flags += (char)fmt[i++];
        int width = -1;
        if (i < fmt.size() && fmt[i] == u'*') {
            width = (int32_t)next32(); i++;
            if (width < 0) { flags += '-'; width = -width; }
        } else {
            while (i < fmt.size() && fmt[i] >= u'0' && fmt[i] <= u'9')
                width = (width < 0 ? 0 : width * 10) + (fmt[i++] - u'0');
        }
        int precision = -1;
        if (i < fmt.size() && fmt[i] == u'.') {
            i++;
            precision = 0;
            if (i < fmt.size() && fmt[i] == u'*') { precision = (int32_t)next32(); i++; }
            else while (i < fmt.size() && fmt[i] >= u'0' && fmt[i] <= u'9') precision = precision * 10 + (fmt[i++] - u'0');
        }

        enum { LenDefault, LenShort, LenLong, LenInt64 } len = LenDefault;
        bool forceWide = false, forceNarrow = false;
        while (i < fmt.size()) {
            char16_t c = fmt[i];
            if (c == u'h') { len = LenShort; forceNarrow = true; i++; }
            else if (c == u'l') {
                if (i + 1 < fmt.size() && fmt[i + 1] == u'l') { len = LenInt64; i += 2; }
                else { len = LenLong; forceWide = true; i++; }
            }
            else if (c == u'w') { forceWide = true; i++; }
            else if (c == u'L') { i++; }  // long double is double in MSVC
            else if (c == u'I') {
                if (i + 2 < fmt.size() && fmt[i + 1] == u'6' && fmt[i + 2] == u'4') { len = LenInt64; i += 3; }
                else if (i + 2 < fmt.size() && fmt[i + 1] == u'3' && fmt[i + 2] == u'2') { i += 3; }
                else i++;  // I = pointer-sized, 32-bit here
            }
            else break;
        }
        if (i >= fmt.size()) break;
        char16_t conv = fmt[i];

        std::string spec = "%" + flags;
        if (width >= 0) spec += std::to_string(width);
        if (precision >= 0) spec += "." + std::to_string(precision);

        auto pad = [&](std::u16string body) {
            if (width > 0 && (int)body.size() < width) {
                std::u16string fill((size_t)width - body.size(), u' ');
                body = (flags.find('-') != std::string::npos) ? body + fill : fill + body;
            }
            out += body;
        };

        char tmp[512];
        switch (conv) {
        case u's': case u'S': {
            bool wideArg = (conv == u's') == wideFamily;
            if (forceWide) wideArg = true;
            if (forceNarrow) wideArg = false;
            uint32_t ptr = next32();
            std::u16string body;
            size_t limit = precision >= 0 ? (size_t)precision : SIZE_MAX;
            if (!ptr) {
                const char* nul = "(null)";
                for (size_t k = 0; nul[k] && k < limit; k++) body += (char16_t)nul[k];
            } else if (uint8_t* p = guest::ptr(ptr)) {
                if (wideArg) {
                    const uint16_t* w = (const uint16_t*)p;
                    for (size_t k = 0; k < limit && w[k]; k++) body += (char16_t)w[k];
                } else {
                    for (size_t k = 0; k < limit && p[k]; k++) body += (char16_t)p[k];
                }
            }
            pad(body);
            break;
        }
        case u'c': case u'C': {
            bool wideArg = (conv == u'c') == wideFamily;
            if (forceWide) wideArg = true;
            if (forceNarrow) wideArg = false;
            uint32_t v = next32();
            char16_t ch = (char16_t)(v & 0xFFFF);
            if (!wideArg) {
                static const char16_t kCp1252[32] = {
                    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
                    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
                };
                uint8_t b = (uint8_t)v;
                ch = (b >= 0x80 && b <= 0x9F) ? kCp1252[b - 0x80] : (char16_t)b;
            }
            pad(std::u16string(1, ch));
            break;
        }
        case u'd': case u'i':
            if (len == LenInt64) snprintf(tmp, sizeof(tmp), (spec + "lld").c_str(), (long long)next64());
            else if (len == LenShort) snprintf(tmp, sizeof(tmp), (spec + "d").c_str(), (int)(int16_t)next32());
            else snprintf(tmp, sizeof(tmp), (spec + "d").c_str(), (int)(int32_t)next32());
            appendAscii(tmp);
            break;
        case u'u': case u'o': case u'x': case u'X': {
            char c = (char)conv;
            if (userWsprintf && (c == 'x' || c == 'X') && len != LenInt64 &&
                flags.find('#') != std::string::npos) {
                // wsprintf pads the digits to the width and puts "0x" in front, so
                // "%#04x" of 0x409 is "0x0409" (the CRT gives "0x409").
                uint32_t v = next32();
                if (len == LenShort) v = (uint16_t)v;
                std::string digitSpec = spec;
                digitSpec.erase(std::remove(digitSpec.begin(), digitSpec.end(), '#'), digitSpec.end());
                snprintf(tmp, sizeof(tmp), (digitSpec + c).c_str(), (unsigned)v);
                if (v != 0) appendAscii(c == 'x' ? "0x" : "0X");
                appendAscii(tmp);
                break;
            }
            if (len == LenInt64) snprintf(tmp, sizeof(tmp), (spec + "ll" + c).c_str(), (unsigned long long)next64());
            else if (len == LenShort) snprintf(tmp, sizeof(tmp), (spec + c).c_str(), (unsigned)(uint16_t)next32());
            else snprintf(tmp, sizeof(tmp), (spec + c).c_str(), (unsigned)next32());
            appendAscii(tmp);
            break;
        }
        case u'p':
            snprintf(tmp, sizeof(tmp), "%08X", (unsigned)next32());
            pad(std::u16string(tmp, tmp + strlen(tmp)));
            break;
        case u'e': case u'E': case u'f': case u'g': case u'G': case u'a': case u'A': {
            double d;
            uint64_t raw = next64();
            memcpy(&d, &raw, sizeof(d));
            snprintf(tmp, sizeof(tmp), (spec + (char)conv).c_str(), d);
            appendAscii(tmp);
            break;
        }
        case u'n':
            next32();  // not supported: consume the pointer, write nothing
            break;
        default:
            out += conv;
            break;
        }
    }
    return out;
}

std::u16string ReadGuestU16(uint32_t addr) {
    std::u16string s;
    uint8_t* p = addr ? guest::ptr(addr) : nullptr;
    if (!p) return s;
    for (const uint16_t* w = (const uint16_t*)p; *w; w++) s += (char16_t)*w;
    return s;
}

// Writes at most count units (count == SIZE_MAX: unbounded) and follows _vsnwprintf:
// returns the length when it fits with its terminator, count without a terminator
// when it fits exactly, and -1 when truncated.
int WriteGuestU16(uint32_t addr, const std::u16string& s, size_t count) {
    uint8_t* p = addr ? guest::ptr(addr) : nullptr;
    if (!p) return -1;
    uint16_t* w = (uint16_t*)p;
    size_t n = std::min(s.size(), count);
    for (size_t k = 0; k < n; k++) w[k] = (uint16_t)s[k];
    if (s.size() < count) { w[s.size()] = 0; return (int)s.size(); }
    return s.size() == count ? (int)count : -1;
}


// Narrow-family wrapper: guest bytes in, guest bytes out.
std::string FormatGuestPrintfA(const std::string& fmt, uint32_t argsAddr,
                               bool userWsprintf) {
    std::u16string wideFmt;
    wideFmt.reserve(fmt.size());
    for (unsigned char c : fmt) wideFmt += (char16_t)c;
    std::u16string out = FormatGuestPrintf(wideFmt, argsAddr, false, userWsprintf);
    std::string text;
    text.reserve(out.size());
    for (char16_t c : out) text += (char)(c & 0xFF);
    return text;
}

}  // namespace guestprintf

using namespace guestprintf;

// ntdll!_vsnprintf: at most count bytes; the length when it fits with its
// terminator, count when it fits exactly, -1 when truncated.
int __cdecl Vsnprintf(char* buffer, size_t count, const char* format, void* argptr) {
    if (!buffer || !format) return -1;
    const std::string out = FormatGuestPrintfA(guest::read_string(format), (uint32_t)(uintptr_t)argptr);
    const uint32_t dst = (uint32_t)(uintptr_t)buffer;
    const size_t n = std::min(out.size(), count);
    for (size_t i = 0; i < n; ++i) guest::wr8(dst + i, (uint8_t)out[i]);
    if (out.size() < count) {
        guest::wr8(dst + out.size(), 0);
        return (int)out.size();
    }
    return out.size() == count ? (int)count : -1;
}

// ntdll!_vsnprintf_s with _TRUNCATE-style semantics: never more than size - 1
// characters plus the terminator.
int __cdecl Vsnprintf_s(char* buffer, size_t size, size_t count, const char* format, void* argptr) {
    if (!buffer || !size) return -1;
    const size_t limit = std::min(size - 1, count);
    const int r = Vsnprintf(buffer, limit, format, argptr);
    if (r < 0 || (size_t)r == limit) guest::wr8((uint32_t)(uintptr_t)buffer + limit, 0);
    return r == (int)limit && limit < count ? -1 : r;
}

// ntdll!_vsnwprintf
int __cdecl Vsnwprintf(wchar_t* buffer, size_t count, const wchar_t* format, void* argptr) {
    if (!buffer || !format) return -1;
    std::u16string fmt = ReadGuestU16((uint32_t)(uintptr_t)format);
    std::u16string out = FormatGuestPrintf(fmt, (uint32_t)(uintptr_t)argptr, true);
    return WriteGuestU16((uint32_t)(uintptr_t)buffer, out, count);
}
} // namespace User32

// fl_override.h: for port overrides that supply the CRT's printf family.
extern "C" int fl_guest_vsnprintf(Ctx*, uint32_t buf, uint32_t count, uint32_t fmt, uint32_t va, int wide) {
    void* const args = (void*)(uintptr_t)va;
    return wide ? User32::Vsnwprintf((wchar_t*)(uintptr_t)buf, count, (const wchar_t*)(uintptr_t)fmt, args)
                : User32::Vsnprintf((char*)(uintptr_t)buf, count, (const char*)(uintptr_t)fmt, args);
}

// ntdll's printf exports, which Wine DLLs (msvcrt, mmdevapi) import.
#include "../api.hpp"
namespace {
// Guest SIZE_T is 32 bits.
int NtVsnprintf(char* b, uint32_t n, const char* f, void* a) { return User32::Vsnprintf(b, n, f, a); }
int NtVsnwprintf(wchar_t* b, uint32_t n, const wchar_t* f, void* a) { return User32::Vsnwprintf(b, n, f, a); }
int NtVsnprintf_s(char* b, uint32_t s, uint32_t n, const char* f, void* a) {
    // _TRUNCATE ((size_t)-1) is 0xffffffff in the guest.
    return User32::Vsnprintf_s(b, s, n == 0xffffffffu ? SIZE_MAX : n, f, a);
}
}  // namespace
extern "C" const ApiDef ntdll_printf_apis[] = {
    {"ntdll.dll", "_vsnprintf", -1, &api::Thunk<&NtVsnprintf>::invoke},
    {"ntdll.dll", "_vsnwprintf", -1, &api::Thunk<&NtVsnwprintf>::invoke},
    {"ntdll.dll", "_vsnprintf_s", -1, &api::Thunk<&NtVsnprintf_s>::invoke},
};
extern "C" const size_t ntdll_printf_api_count = sizeof ntdll_printf_apis / sizeof ntdll_printf_apis[0];
