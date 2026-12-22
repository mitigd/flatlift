#pragma once
// printf-style formatting against guest varargs (32-bit MSVC argument sizes),
// shared by ntdll's _vsnprintf family (GuestPrintf.cpp) and user32's wsprintf
// family (user32/WsPrintf.cpp). The C runtime's printf family is Wine's.

#include <cstddef>
#include <cstdint>
#include <string>


namespace User32 {
namespace guestprintf {
// Formats fmt against guest arguments at argsAddr. In the wide family %s/%c take
// wide arguments and %S/%hs/%hc narrow ones; in the narrow family the reverse.
// userWsprintf selects user32's wsprintf rules where they differ from the CRT's:
// the "0x" that '#' adds to %x/%X is not counted in the field width.
std::u16string FormatGuestPrintf(const std::u16string& fmt, uint32_t argsAddr, bool wideFamily,
                                 bool userWsprintf = false);
// Narrow-family wrapper: guest bytes in, guest bytes out.
std::string FormatGuestPrintfA(const std::string& fmt, uint32_t argsAddr,
                               bool userWsprintf = false);
std::u16string ReadGuestU16(uint32_t addr);
// Writes at most count units (SIZE_MAX: unbounded), as _vsnwprintf: the length when
// it fits with its terminator, count when it fits exactly, -1 when truncated.
int WriteGuestU16(uint32_t addr, const std::u16string& s, size_t count);
}  // namespace guestprintf
} // namespace User32
