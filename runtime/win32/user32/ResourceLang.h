// Which language entry a resource lookup without an explicit language uses.
// Windows tries the user's UI language first, so multilingual EXEs (Gothic's
// starter ships Russian, German, English, French and Italian string tables)
// show the user's language rather than whichever sorts first in the directory.
#pragma once
#include <cstdint>
#include <cstring>

// `entries` points at the language level's IMAGE_RESOURCE_DIRECTORY_ENTRY array
// (8 bytes each, language ID in the low word of the first DWORD).
// Order: user language (en-US 0x409), same primary language, LANG_NEUTRAL, first.
namespace User32 {
inline int PreferredResourceLangIndex(const uint8_t* entries, int count, uint16_t userLang = 0x0409) {
    if (!entries || count <= 0) return 0;
    auto langAt = [&](int i) {
        uint32_t name;
        std::memcpy(&name, entries + (size_t)i * 8, 4);
        return (uint16_t)(name & 0xFFFF);
    };
    for (int i = 0; i < count; i++) if (langAt(i) == userLang) return i;
    for (int i = 0; i < count; i++) if ((langAt(i) & 0x3FF) == (userLang & 0x3FF)) return i;
    for (int i = 0; i < count; i++) if ((langAt(i) & 0x3FF) == 0) return i; // LANG_NEUTRAL (any sublanguage)
    return 0;
}
} // namespace User32
