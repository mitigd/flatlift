#include "ResourceManager.h"
#include "PeFormat.h"
#include "ResourceLang.h"
#include <iostream>
#include <fstream>
#include <cstring>

// Helper to read data safely
namespace User32 {
template<typename T>
static bool ReadStruct(const uint8_t*& ptr, const uint8_t* end, T& out) {
    if (ptr + sizeof(T) > end) return false;
    std::memcpy(&out, ptr, sizeof(T));
    ptr += sizeof(T);
    return true;
}

uint16_t ResourceManager::ReadWord(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 2 > end) return 0;
    uint16_t val = *(uint16_t*)ptr;
    ptr += 2;
    return val;
}

uint32_t ResourceManager::ReadDWord(const uint8_t*& ptr, const uint8_t* end) {
    if (ptr + 4 > end) return 0;
    uint32_t val = *(uint32_t*)ptr;
    ptr += 4;
    return val;
}

std::wstring ResourceManager::ReadWString(const uint8_t*& ptr, const uint8_t* end) {
    std::wstring result;
    while (ptr + 2 <= end) {
        // UTF-16LE unit; wchar_t is 4 bytes on Linux, so never read through wchar_t*.
        wchar_t ch = (wchar_t)(ptr[0] | (ptr[1] << 8));
        ptr += 2;
        if (ch == 0) break;
        result += ch;
    }
    return result;
}

void ResourceManager::AlignToDWord(const uint8_t*& ptr) {
    uintptr_t addr = (uintptr_t)ptr;
    uintptr_t aligned = (addr + 3) & ~3;
    ptr = (const uint8_t*)aligned;
}

uint32_t ResourceManager::RvaToFileOffset(const uint8_t* peData, uint32_t rva) {
    PeFormat::DosHeader dosHeader;
    std::memcpy(&dosHeader, peData, sizeof(dosHeader));
    
    const uint8_t* peHeader = peData + dosHeader.e_lfanew;
    const uint8_t* ptr = peHeader + 4; // Skip PE signature
    
    PeFormat::FileHeader fileHeader;
    std::memcpy(&fileHeader, ptr, sizeof(fileHeader));
    ptr += sizeof(fileHeader) + fileHeader.SizeOfOptionalHeader;
    
    // Iterate through sections
    for (int i = 0; i < fileHeader.NumberOfSections; i++) {
        PeFormat::SectionHeader section;
        std::memcpy(&section, ptr, sizeof(section));
        ptr += sizeof(section);
        
        if (rva >= section.VirtualAddress && rva < section.VirtualAddress + section.SizeOfRawData) {
            return section.PointerToRawData + (rva - section.VirtualAddress);
        }
    }
    
    return 0;
}

bool ResourceManager::FindResourceById(const uint8_t* peData, size_t peSize,
                                       uint16_t type, uint16_t id,
                                       const uint8_t** outData, size_t* outSize) {
    // Read DOS header
    if (peSize < sizeof(PeFormat::DosHeader)) return false;
    PeFormat::DosHeader dosHeader;
    std::memcpy(&dosHeader, peData, sizeof(dosHeader));
    
    if (dosHeader.e_magic != 0x5A4D) return false; // "MZ"
    
    // Read PE header
    if (dosHeader.e_lfanew + 4 + sizeof(PeFormat::FileHeader) + sizeof(PeFormat::OptionalHeader32) > peSize) {
        return false;
    }
    
    const uint8_t* peHeader = peData + dosHeader.e_lfanew;
    if (*(uint32_t*)peHeader != 0x00004550) return false; // "PE\0\0"
    
    PeFormat::FileHeader fileHeader;
    std::memcpy(&fileHeader, peHeader + 4, sizeof(fileHeader));
    
    PeFormat::OptionalHeader32 optHeader;
    std::memcpy(&optHeader, peHeader + 4 + sizeof(fileHeader), sizeof(optHeader));
    
    // Get resource directory RVA
    if (optHeader.NumberOfRvaAndSizes < 3) return false;
    uint32_t resourceRva = optHeader.DataDirectory[PeFormat::kDirectoryResource].VirtualAddress;
    if (resourceRva == 0) return false;
    
    uint32_t resourceOffset = RvaToFileOffset(peData, resourceRva);
    if (resourceOffset == 0 || resourceOffset >= peSize) return false;
    
    const uint8_t* resourceBase = peData + resourceOffset;
    
    // Navigate resource directory: Root -> Type -> Name/ID -> Language
    auto navigate = [&](const uint8_t* dirStart, uint32_t searchId, bool isLast) -> const uint8_t* {
        PeFormat::ResourceDirectory dir;
        std::memcpy(&dir, dirStart, sizeof(dir));
        
        uint32_t totalEntries = dir.NumberOfNamedEntries + dir.NumberOfIdEntries;
        const uint8_t* entry = dirStart + sizeof(PeFormat::ResourceDirectory);
        
        // Skip named entries, search ID entries
        entry += dir.NumberOfNamedEntries * sizeof(PeFormat::ResourceDirectoryEntry);
        
        for (uint32_t i = 0; i < dir.NumberOfIdEntries; i++) {
            PeFormat::ResourceDirectoryEntry e;
            std::memcpy(&e, entry, sizeof(e));
            entry += sizeof(e);
            
            if ((e.Name & 0xFFFF) == searchId) {
                if (isLast) {
                    // This is a data entry
                    PeFormat::ResourceDataEntry dataEntry;
                    std::memcpy(&dataEntry, resourceBase + (e.OffsetToData & 0x7FFFFFFF), sizeof(dataEntry));
                    
                    uint32_t dataOffset = RvaToFileOffset(peData, dataEntry.OffsetToData);
                    *outData = peData + dataOffset;
                    *outSize = dataEntry.Size;
                    return *outData;
                }
                // Navigate to subdirectory
                return resourceBase + (e.OffsetToData & 0x7FFFFFFF);
            }
        }
        return nullptr;
    };
    
    // Find Type
    const uint8_t* typeDir = navigate(resourceBase, type, false);
    if (!typeDir) return false;
    
    // Find ID
    const uint8_t* idDir = navigate(typeDir, id, false);
    if (!idDir) return false;
    
    // Language: the user's, as Windows picks (see ResourceLang.h)
    PeFormat::ResourceDirectory langDir;
    std::memcpy(&langDir, idDir, sizeof(langDir));
    
    if (langDir.NumberOfIdEntries == 0 && langDir.NumberOfNamedEntries == 0) return false;
    
    const uint8_t* langEntry = idDir + sizeof(PeFormat::ResourceDirectory);
    // Skip named, choose among the ID entries
    langEntry += langDir.NumberOfNamedEntries * sizeof(PeFormat::ResourceDirectoryEntry);
    langEntry += PreferredResourceLangIndex(langEntry, langDir.NumberOfIdEntries) * sizeof(PeFormat::ResourceDirectoryEntry);
    
    PeFormat::ResourceDirectoryEntry e;
    std::memcpy(&e, langEntry, sizeof(e));
    
    PeFormat::ResourceDataEntry dataEntry;
    std::memcpy(&dataEntry, resourceBase + (e.OffsetToData & 0x7FFFFFFF), sizeof(dataEntry));
    
    uint32_t dataOffset = RvaToFileOffset(peData, dataEntry.OffsetToData);
    *outData = peData + dataOffset;
    *outSize = dataEntry.Size;
    
    return true;
}

bool ResourceManager::LoadMenuResourceById(const std::string& exePath,
                                           uint16_t menuId,
                                           Menu& outMenu) {
    // Load PE file
    std::ifstream file(exePath, std::ios::binary | std::ios::ate);
    if (!file) {
        LOG_INFO << "[ResourceManager] Failed to open: " << exePath << std::endl;
        return false;
    }
    
    size_t fileSize = file.tellg();
    file.seekg(0);
    
    std::vector<uint8_t> peData(fileSize);
    file.read((char*)peData.data(), fileSize);
    file.close();
    
    // Find menu resource
    const uint8_t* resourceData;
    size_t resourceSize;
    
    if (!FindResourceById(peData.data(), peData.size(), RT_MENU, menuId, &resourceData, &resourceSize)) {
        LOG_INFO << "[ResourceManager] Menu resource " << menuId << " not found" << std::endl;
        return false;
    }
    
    LOG_INFO << "[ResourceManager] Found menu resource " << menuId << ", size=" << resourceSize << std::endl;
    
    // Parse menu template
    return ParseMenuTemplate(resourceData, resourceSize, outMenu);
}

bool ResourceManager::LoadMenuResource(const std::string& exePath,
                                      const std::wstring& menuName,
                                      Menu& outMenu) {
    // For now, assume it's an ID if numeric
    if (!menuName.empty() && menuName[0] >= L'0' && menuName[0] <= L'9') {
        uint16_t id = std::stoi(menuName);
        return LoadMenuResourceById(exePath, id, outMenu);
    }
    
    // Named resources not yet implemented
    std::wcout << L"[ResourceManager] Named resources not yet supported: " << menuName << std::endl;
    return false;
}

// Load a string resource from the PE string table
bool ResourceManager::LoadStringResource(const std::string& exePath,
                                        uint16_t stringId,
                                        std::string& outString) {
    // Open PE file
    std::ifstream file(exePath, std::ios::binary);
    if (!file) {
        LOG_INFO << "[ResourceManager] LoadStringResource: failed to open file '" << exePath << "'" << std::endl;
        return false;
    }
    
    // Read entire file
    file.seekg(0, std::ios::end);
    size_t fileSize = file.tellg();
    file.seekg(0, std::ios::beg);
    
    std::vector<uint8_t> peData(fileSize);
    file.read((char*)peData.data(), fileSize);
    
    // String resources are stored in blocks of 16 strings
    // The resource ID for a string block is (stringId / 16) + 1
    // The index within the block is (stringId % 16)
    uint16_t blockId = (stringId / 16) + 1;
    uint16_t indexInBlock = stringId % 16;
    
    LOG_INFO << "[ResourceManager] LoadStringResource: stringId=" << stringId
             << " blockId=" << blockId << " indexInBlock=" << indexInBlock << std::endl;
    
    const uint8_t* resourceData = nullptr;
    size_t resourceSize = 0;
    
    if (!FindResourceById(peData.data(), peData.size(), RT_STRING, blockId,
                         &resourceData, &resourceSize)) {
        LOG_INFO << "[ResourceManager] LoadStringResource: FindResourceById failed for blockId=" << blockId << std::endl;
        return false;
    }
    
    // Parse the string block
    const uint8_t* ptr = resourceData;
    const uint8_t* end = resourceData + resourceSize;
    
    // Skip to the desired string index
    for (int i = 0; i < indexInBlock && ptr < end; i++) {
        uint16_t len = ReadWord(ptr, end);
        ptr += len * 2; // Skip wide chars
    }
    
    // Read the target string
    if (ptr >= end) return false;
    
    uint16_t len = ReadWord(ptr, end);
    if (len == 0 || ptr + len * 2 > end) {
        return false;
    }
    
    // Convert wide string to narrow string
    std::wstring wstr;
    for (int i = 0; i < len; i++) {
        wstr += (wchar_t)(ptr[0] | (ptr[1] << 8));
        ptr += 2;
    }
    
    // Convert to narrow string
    outString.clear();
    for (wchar_t wc : wstr) {
        outString += (char)wc; // Simple conversion
    }
    
    return true;
}

bool ResourceManager::ParseMenuTemplate(const uint8_t* data, size_t size,
                                        Menu& menu) {
    const uint8_t* ptr = data;
    const uint8_t* end = data + size;
    
    // Check if MENUEX format (version = 1, offset = 4)
    uint16_t version = ReadWord(ptr, end);
    uint16_t offset = ReadWord(ptr, end);
    
    bool isEx = (version == 1 && offset == 4);
    
    if (isEx) {
        menu.helpId = ReadDWord(ptr, end);
    }
    
    LOG_INFO << "[ResourceManager] Parsing menu (Extended=" << isEx << ")" << std::endl;
    
    // Parse menu items
    std::map<uint32_t, Menu> popupMenus;
    uint32_t& nextHandle = s_nextMenuHandle;
    
    return ParseMenuItems(ptr, end, menu.items, popupMenus, nextHandle, isEx);
}

bool ResourceManager::ParseMenuItems(const uint8_t*& ptr, const uint8_t* end,
                                     std::vector<MenuItem>& items,
                                     std::map<uint32_t, Menu>& popupMenus,
                                     uint32_t& nextHandle,
                                     bool isEx) {
    while (ptr < end) {
        MenuItem item;
        
        if (isEx) {
            // MENUEX format
            AlignToDWord(ptr);
            item.flags = ReadDWord(ptr, end);
            uint32_t state = ReadDWord(ptr, end);
            item.flags |= state & 0x108Bu; // MFS_* state flags
            item.id = ReadDWord(ptr, end);
            uint16_t wFlags = ReadWord(ptr, end);
            item.text = ReadWString(ptr, end);
            
            bool isLast = (wFlags & 0x80) != 0;
            bool hasPopup = (wFlags & 0x01) != 0;
            
            if (hasPopup) {
                AlignToDWord(ptr);
                uint32_t helpId = ReadDWord(ptr, end);
                
                // Create submenu
                item.subMenuHandle = nextHandle++;
                item.flags |= 0x0010; // MF_POPUP
                
                LOG_INFO << "[ResourceManager]   Popup: '" << std::string(item.text.begin(), item.text.end()) << "' handle=" << item.subMenuHandle << std::endl;

                Menu submenu;
                submenu.handle = item.subMenuHandle;
                submenu.isPopup = true;
                submenu.helpId = helpId;
                
                ParseMenuItems(ptr, end, submenu.items, popupMenus, nextHandle, isEx);
                popupMenus[item.subMenuHandle] = submenu;
                s_menus[item.subMenuHandle] = submenu;
            } else {
                LOG_INFO << "[ResourceManager]   Item: '" << std::string(item.text.begin(), item.text.end()) << "' id=" << item.id << std::endl;
            }
            
            items.push_back(item);
            
            if (isLast) break;
        } else {
            // Standard MENU format
            item.flags = ReadWord(ptr, end);
            const bool isLast = (item.flags & 0x0080) != 0; // MF_END is not MF_HILITE
            item.flags &= ~0x0080u;
            
            if (item.flags & 0x0010) { // MF_POPUP
                item.subMenuHandle = nextHandle++;
                item.id = item.subMenuHandle;
                item.text = ReadWString(ptr, end);
                
                LOG_INFO << "[ResourceManager]   Popup: '" << std::string(item.text.begin(), item.text.end()) << "' handle=" << item.subMenuHandle << std::endl;

                Menu submenu;
                submenu.handle = item.subMenuHandle;
                submenu.isPopup = true;
                
                ParseMenuItems(ptr, end, submenu.items, popupMenus, nextHandle, isEx);
                popupMenus[item.subMenuHandle] = submenu;
                s_menus[item.subMenuHandle] = submenu;
            } else {
                item.id = ReadWord(ptr, end);
                item.text = ReadWString(ptr, end);
                LOG_INFO << "[ResourceManager]   Item: '" << std::string(item.text.begin(), item.text.end()) << "' id=" << item.id << std::endl;
            }
            
            if (!item.subMenuHandle && item.text.empty()) item.flags |= 0x0800u; // MF_SEPARATOR
            if (item.flags & 0x0800u) {
                item.text.clear();
                item.flags |= 3; // MF_GRAYED | MF_DISABLED
            }
            items.push_back(item);

            if (isLast) break;
        }
    }
    
    return true;
}
} // namespace User32
