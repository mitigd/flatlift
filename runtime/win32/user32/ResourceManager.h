#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include "user32_internal.hpp"

// Resource types
#ifdef RT_MENU
#undef RT_MENU
#endif
#define RT_MENU 4

#ifdef RT_STRING
#undef RT_STRING
#endif
#define RT_STRING 6

namespace User32 {
class ResourceManager {
public:
    // Load a menu resource from a PE file
    static bool LoadMenuResource(const std::string& exePath, 
                                 const std::wstring& menuName,
                                 Menu& outMenu);
    
    // Load a menu resource by ID
    static bool LoadMenuResourceById(const std::string& exePath,
                                     uint16_t menuId,
                                     Menu& outMenu);
    
    // Load a string resource by ID
    static bool LoadStringResource(const std::string& exePath,
                                   uint16_t stringId,
                                   std::string& outString);

    // Menu template parsers
    static bool ParseMenuTemplate(const uint8_t* data, size_t size,
                                  Menu& menu);
    
    static bool ParseMenuItems(const uint8_t*& ptr, const uint8_t* end,
                               std::vector<MenuItem>& items,
                               std::map<uint32_t, Menu>& popupMenus,
                               uint32_t& nextHandle,
                               bool isEx);
    
    // Utility functions
    static uint32_t RvaToFileOffset(const uint8_t* peData, uint32_t rva);
    static std::wstring ReadWString(const uint8_t*& ptr, const uint8_t* end);
    static uint16_t ReadWord(const uint8_t*& ptr, const uint8_t* end);
    static uint32_t ReadDWord(const uint8_t*& ptr, const uint8_t* end);
    static void AlignToDWord(const uint8_t*& ptr);

private:
    // PE parsing helpers
    static bool FindResourceById(const uint8_t* peData, size_t peSize,
                            uint16_t type, uint16_t id,
                            const uint8_t** outData, size_t* outSize);
    
    static bool FindResourceByName(const uint8_t* peData, size_t peSize,
                                   uint16_t type, const std::wstring& name,
                                   const uint8_t** outData, size_t* outSize);
};
} // namespace User32
