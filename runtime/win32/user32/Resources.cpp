// Description: Resource loading: strings, bitmaps, icons, cursors, images
#include "user32_internal.hpp"
#include "wm/Common/PerfCounters.h"
#include "ResourceLang.h"
#include <SDL3/SDL.h>
#include <string>
#include <cstdio>
#include <cctype>
#include <deque>
#include <algorithm>
#include <thread>
#include <functional>
#include <chrono>
#include <cstring>

// ============================================================

namespace User32 {
struct PE_IMAGE_DOS_HEADER {
    uint16_t e_magic; uint16_t e_cblp; uint16_t e_cp; uint16_t e_crlc;
    uint16_t e_cparhdr; uint16_t e_minalloc; uint16_t e_maxalloc;
    uint16_t e_ss; uint16_t e_sp; uint16_t e_csum; uint16_t e_ip; uint16_t e_cs;
    uint16_t e_lfarlc; uint16_t e_ovno; uint16_t e_res[4]; uint16_t e_oemid;
    uint16_t e_oeminfo; uint16_t e_res2[10]; uint32_t e_lfanew;
};
struct PE_IMAGE_FILE_HEADER {
    uint16_t Machine; uint16_t NumberOfSections; uint32_t TimeDateStamp;
    uint32_t PointerToSymbolTable; uint32_t NumberOfSymbols;
    uint16_t SizeOfOptionalHeader; uint16_t Characteristics;
};
struct PE_IMAGE_DATA_DIRECTORY { uint32_t VirtualAddress; uint32_t Size; };
struct PE_IMAGE_OPTIONAL_HEADER32 {
    uint16_t Magic; uint8_t MajorLinkerVersion; uint8_t MinorLinkerVersion;
    uint32_t SizeOfCode; uint32_t SizeOfInitializedData;
    uint32_t SizeOfUninitializedData; uint32_t AddressOfEntryPoint;
    uint32_t BaseOfCode; uint32_t BaseOfData; uint32_t ImageBase;
    uint32_t SectionAlignment; uint32_t FileAlignment;
    uint16_t MajorOperatingSystemVersion; uint16_t MinorOperatingSystemVersion;
    uint16_t MajorImageVersion; uint16_t MinorImageVersion;
    uint16_t MajorSubsystemVersion; uint16_t MinorSubsystemVersion;
    uint32_t Win32VersionValue; uint32_t SizeOfImage; uint32_t SizeOfHeaders;
    uint32_t CheckSum; uint16_t Subsystem; uint16_t DllCharacteristics;
    uint32_t SizeOfStackReserve; uint32_t SizeOfStackCommit;
    uint32_t SizeOfHeapReserve; uint32_t SizeOfHeapCommit;
    uint32_t LoaderFlags; uint32_t NumberOfRvaAndSizes;
    PE_IMAGE_DATA_DIRECTORY DataDirectory[16];
};
struct PE_IMAGE_NT_HEADERS32 {
    uint32_t Signature; PE_IMAGE_FILE_HEADER FileHeader;
    PE_IMAGE_OPTIONAL_HEADER32 OptionalHeader;
};





int LoadStringA(void* hInstance, uint32_t uID, char* lpBuffer, int nBufferMax) {
    LOG_INFO << "[API] LoadStringA hInstance=0x" << std::hex << (uintptr_t)hInstance << std::dec << " ID=" << uID << std::endl;
    if (!lpBuffer || nBufferMax <= 0) return 0;
    uID &= 0xFFFF;

    // hInstance=NULL means "caller's module" — infer from return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        uint32_t modBase = guest::image_base(returnAddr);
        if (modBase != 0) {
            hInstance = (void*)(uintptr_t)modBase;
            LOG_INFO << "[User32] LoadStringA: inferred hInstance=0x" << std::hex << modBase << std::dec
                      << " from returnAddr=0x" << std::hex << returnAddr << std::dec << std::endl;
        } else {
            hInstance = (void*)(uintptr_t)g_image_base;
        }
    }

    // String resources are stored in blocks of 16 strings.
    // Block ID = (uID / 16) + 1,  Index in block = uID % 16
    uint32_t blockId = (uID / 16) + 1;
    uint32_t indexInBlock = uID % 16;

    void* resDirInfo = GetResourceDirectory(hInstance);
    if (resDirInfo) {
        // Level 1: Type (RT_STRING = 6)
        PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* typeEntry =
            (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)FindResourceEntry(hInstance, resDirInfo, 6, true);
        if (typeEntry && (typeEntry->OffsetToData & 0x80000000)) {
            uint8_t* typeDirPtr = (uint8_t*)resDirInfo + (typeEntry->OffsetToData & 0x7FFFFFFF);

            // Level 2: Block ID
            PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* nameEntry =
                (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)FindResourceEntry(hInstance, typeDirPtr, blockId, true);
            if (nameEntry && (nameEntry->OffsetToData & 0x80000000)) {
                uint8_t* langDirPtr = (uint8_t*)resDirInfo + (nameEntry->OffsetToData & 0x7FFFFFFF);
                PE_IMAGE_RESOURCE_DIRECTORY* langDir = (PE_IMAGE_RESOURCE_DIRECTORY*)langDirPtr;

                // Level 3: Language (the user's, as Windows picks)
                if (langDir->NumberOfIdEntries + langDir->NumberOfNamedEntries > 0) {
                    const uint8_t* langEntries = (uint8_t*)langDir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY);
                    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* langEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)langEntries +
                        PreferredResourceLangIndex(langEntries, langDir->NumberOfIdEntries + langDir->NumberOfNamedEntries);

                    if (!(langEntry->OffsetToData & 0x80000000)) {
                        PE_IMAGE_RESOURCE_DATA_ENTRY* dataEntry =
                            (PE_IMAGE_RESOURCE_DATA_ENTRY*)((uint8_t*)resDirInfo + langEntry->OffsetToData);

                        uintptr_t base = (uintptr_t)hInstance;
                        if (base == 0) base = g_image_base;

                        uint8_t* blockPtr = guest::ptr(base + dataEntry->OffsetToData);
                        if (blockPtr) {
                            // Parse block: 16 Pascal-style wide strings (WORD len + WCHARs)
                            uint16_t* pStr = (uint16_t*)blockPtr;
                            for (uint32_t i = 0; i <= 15; i++) {
                                uint16_t len = *pStr++;
                                if (i == indexInBlock) {
                                    if (len == 0) {
                                        LOG_INFO << "[User32] LoadStringA: ID=" << uID << " found but empty" << std::endl;
                                        return 0;
                                    }
                                    // Convert wide string to ANSI and write to guest buffer
                                    uint8_t* guestBuf = guest::ptr((uintptr_t)lpBuffer);
                                    if (guestBuf) {
                                        int copyLen = std::min((int)len, nBufferMax - 1);
                                        for (int j = 0; j < copyLen; j++) {
                                            guestBuf[j] = (char)pStr[j]; // simple wide->narrow
                                        }
                                        guestBuf[copyLen] = '\0';
                                        LOG_INFO << "[User32] LoadStringA: ID=" << uID << " -> '"
                                                  << std::string((char*)guestBuf, copyLen) << "'" << std::endl;
                                        return copyLen;
                                    }
                                }
                                pStr += len; // advance past this entry's characters
                            }
                            LOG_INFO << "[User32] LoadStringA: ID=" << uID << " index " << indexInBlock << " not reached in block" << std::endl;
                        } else {
                            LOG_INFO << "[User32] LoadStringA: ID=" << uID << " failed to get pointer to data RVA 0x"
                                      << std::hex << dataEntry->OffsetToData << std::dec << std::endl;
                        }
                    }
                } else {
                    LOG_INFO << "[User32] LoadStringA: ID=" << uID << " no lang entries for block " << blockId << std::endl;
                }
            } else {
                // Dump available block IDs for diagnosis
                {
                    PE_IMAGE_RESOURCE_DIRECTORY* strDir = (PE_IMAGE_RESOURCE_DIRECTORY*)typeDirPtr;
                    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* ents = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)((uint8_t*)strDir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY));
                    int cnt = strDir->NumberOfNamedEntries + strDir->NumberOfIdEntries;
                    LOG_INFO << "[User32] LoadStringA: ID=" << uID << " block " << blockId << " not found in RT_STRING (available blocks:";
                    for (int di = 0; di < cnt; di++) {
                        if (!(ents[di].Name & 0x80000000)) LOG_INFO << " " << ents[di].Name;
                    }
                    LOG_INFO << ")" << std::endl;
                }
            }
        } else {
            // Dump available resource types for diagnosis
            {
                PE_IMAGE_RESOURCE_DIRECTORY* rootDir = (PE_IMAGE_RESOURCE_DIRECTORY*)resDirInfo;
                PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* ents = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)((uint8_t*)rootDir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY));
                int cnt = rootDir->NumberOfNamedEntries + rootDir->NumberOfIdEntries;
                LOG_INFO << "[User32] LoadStringA: ID=" << uID << " RT_STRING type not found (available types:";
                for (int di = 0; di < cnt; di++) {
                    if (!(ents[di].Name & 0x80000000)) LOG_INFO << " " << ents[di].Name;
                }
                LOG_INFO << ")" << std::endl;
            }
        }
    } else {
        LOG_INFO << "[User32] LoadStringA: ID=" << uID << " failed to get resource directory for instance 0x"
                  << std::hex << (uintptr_t)hInstance << std::dec << std::endl;
    }

    // Fallback for common Win32 system strings when resource directories are not mapped
    if (uID == 4109) { // "read"
        int copyLen = std::min(4, nBufferMax - 1);
        char* aBuf = (char*)guest::ptr((uintptr_t)lpBuffer);
        if (aBuf) {
            memcpy(aBuf, "read", copyLen);
            aBuf[copyLen] = '\0';
            return copyLen;
        }
    } else if (uID == 4110) { // "written"
        int copyLen = std::min(7, nBufferMax - 1);
        char* aBuf = (char*)guest::ptr((uintptr_t)lpBuffer);
        if (aBuf) {
            memcpy(aBuf, "written", copyLen);
            aBuf[copyLen] = '\0';
            return copyLen;
        }
    }

    return 0;
}

int LoadStringW(void* hInstance, uint32_t uID, wchar_t* lpBuffer, int nBufferMax) {
    if (!lpBuffer || nBufferMax <= 0) return 0;
    uID &= 0xFFFF;

    // hInstance=NULL means "caller's module" — infer from return address
    if (hInstance == nullptr) {
        uint32_t returnAddr = guest::return_address();
        uint32_t modBase = guest::image_base(returnAddr);
        hInstance = (void*)(uintptr_t)(modBase != 0 ? modBase : g_image_base);
    }

    // String resources are stored in blocks of 16 strings.
    // Block ID = (uID / 16) + 1
    // Index in block = uID % 16
    uint32_t blockId = (uID / 16) + 1;
    uint32_t indexInBlock = uID % 16;
    
    void* resDirInfo = GetResourceDirectory(hInstance);
    if (resDirInfo) {
        // Find Type 6 (RT_STRING)
        // Level 1: Type
        PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* typeEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)FindResourceEntry(hInstance, resDirInfo, 6, true);
        if (typeEntry && (typeEntry->OffsetToData & 0x80000000)) {
            uint8_t* typeDirPtr = (uint8_t*)resDirInfo + (typeEntry->OffsetToData & 0x7FFFFFFF);
            
            // Level 2: Name (Block ID)
            PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* nameEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)FindResourceEntry(hInstance, typeDirPtr, blockId, true);
            if (nameEntry && (nameEntry->OffsetToData & 0x80000000)) {
                uint8_t* langDirPtr = (uint8_t*)resDirInfo + (nameEntry->OffsetToData & 0x7FFFFFFF);
                PE_IMAGE_RESOURCE_DIRECTORY* langDir = (PE_IMAGE_RESOURCE_DIRECTORY*)langDirPtr;
                
                // Level 3: Language (the user's, as Windows picks)
                if (langDir->NumberOfIdEntries + langDir->NumberOfNamedEntries > 0) {
                    const uint8_t* langEntries = (uint8_t*)langDir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY);
                    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* langEntry = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)langEntries +
                        PreferredResourceLangIndex(langEntries, langDir->NumberOfIdEntries + langDir->NumberOfNamedEntries);
                    
                    if (!(langEntry->OffsetToData & 0x80000000)) {
                        PE_IMAGE_RESOURCE_DATA_ENTRY* dataEntry = (PE_IMAGE_RESOURCE_DATA_ENTRY*)((uint8_t*)resDirInfo + langEntry->OffsetToData);
                        
                        uintptr_t base = (uintptr_t)hInstance;
                        if (base == 0) base = g_image_base;
                        
                        uint8_t* ptr = guest::ptr(base + dataEntry->OffsetToData);
                        if (ptr) {
                            // Parse the block
                            // 16 Pascal strings: WORD length, then WCHARs
                            uint16_t* pStr = (uint16_t*)ptr;
                            for (size_t i = 0; i < 16; i++) {
                                uint16_t len = *pStr++;
                                if (i == indexInBlock) {
                                    // Found our string
                                    if (len == 0) {
                                        LOG_INFO << "[API] LoadStringW ID=" << uID << " Found but empty!" << std::endl;
                                        return 0; 
                                    }
                                    
                                    int copyLen = std::min((int)len, nBufferMax - 1);
                                    
                                    // Write to guest buffer
                                    uint16_t* guestBuf = (uint16_t*)guest::ptr((uintptr_t)lpBuffer);
                                    if (guestBuf) {
                                        for(int j=0; j<copyLen; j++) guestBuf[j] = pStr[j];
                                        guestBuf[copyLen] = 0;
                                        std::wstring logText;
                                        logText.reserve(len);
                                        for (uint16_t j = 0; j < len; ++j) logText.push_back((wchar_t)pStr[j]);
                                        std::wcout << L"[API] LoadStringW ID=" << uID << L" Found: " << logText << std::endl;
                                        return copyLen;
                                    }
                                }
                                pStr += len;
                            }
                        } else {
                            LOG_INFO << "[API] LoadStringW ID=" << uID << " Failed to get pointer to data at RVA 0x" << std::hex << dataEntry->OffsetToData << std::dec << std::endl;
                        }
                    } else {
                        LOG_INFO << "[API] LoadStringW ID=" << uID << " Lang entry is a directory (unsupported depth)" << std::endl;
                    }
                } else {
                    LOG_INFO << "[API] LoadStringW ID=" << uID << " No lang entries found for block " << blockId << std::endl;
                }
            } else {
                LOG_INFO << "[API] LoadStringW ID=" << uID << " Block " << blockId << " not found in RT_STRING" << std::endl;
            }
        } else {
            LOG_INFO << "[API] LoadStringW ID=" << uID << " RT_STRING (6) type not found in resources" << std::endl;
        }
    } else {
        LOG_INFO << "[API] LoadStringW ID=" << uID << " Failed to get resource directory for instance 0x" << std::hex << (uintptr_t)hInstance << std::dec << std::endl;
    }

    // Fallback for common Win32 system strings when resource directories are not mapped
    if (uID == 4109) { // "read"
        if (nBufferMax > 0) return WriteGuestUtf16((uint32_t)(uintptr_t)lpBuffer, "read", (size_t)nBufferMax);
    } else if (uID == 4110) { // "written"
        if (nBufferMax > 0) return WriteGuestUtf16((uint32_t)(uintptr_t)lpBuffer, "written", (size_t)nBufferMax);
    }

    // Fallback if not found
    LOG_INFO << "[API] LoadStringW ID=" << uID << " Not Found (Placeholder)" << std::endl;
    uint16_t* ptr = (uint16_t*)guest::ptr((uintptr_t)lpBuffer);
    if (ptr) {
        std::wstring s = L""; // Empty string on failure to mimic real behavior better than "String_X"
        // Or should we keep placeholder? User wanted *full implementation*. 
        // If resource is missing, returning 0 is correct.
        return 0;
    }
    return 0;
}

static void* LoadBitmapResourceA(void* hInstance, const char* lpBitmapName, bool createDIBSection) {

    std::string name;
    if ((uintptr_t)lpBitmapName < 0x10000) {
        name = "#" + std::to_string((uint32_t)(uintptr_t)lpBitmapName);
    } else {
        GuestString gName = (uint32_t)(uintptr_t)lpBitmapName;
        name = gName ? gName.get() : "NULL";
    }
    LOG_INFO << "[User32] LoadBitmapA: " << name << " hInstance=0x" << std::hex << (uintptr_t)hInstance << std::dec << std::endl;

    // RT_BITMAP = 2
    void* hResInfo = FindResourceA(hInstance, lpBitmapName, (const char*)(uintptr_t)2);
    if (!hResInfo) {
        LOG_INFO << "[User32] LoadBitmapA: Resource not found" << std::endl;
        return nullptr;
    }

    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[User32] LoadBitmapA: Failed to load resource" << std::endl;
        return nullptr;
    }

    uint32_t resSize = SizeofResource(hInstance, hResInfo);

    // Bitmap resource starts with BITMAPINFOHEADER (no BITMAPFILEHEADER)
    uint8_t* bmpData = guest::ptr((uintptr_t)hResData);
    if (!bmpData) {
        LOG_INFO << "[User32] LoadBitmapA: Failed to get pointer to bitmap data" << std::endl;
        return nullptr;
    }

    return CreateBitmapFromDIBPtr(bmpData, resSize, createDIBSection);
}

static void* LoadBitmapResourceW(void* hInstance, const wchar_t* lpBitmapName, bool createDIBSection) {
    // For integer resource IDs, just forward to LoadBitmapA
    if ((uintptr_t)lpBitmapName < 0x10000) {
        return LoadBitmapResourceA(hInstance, (const char*)lpBitmapName, createDIBSection);
    }

    // Convert wide string to narrow for logging and resource lookup

    std::wstring wname = guest::read_wstring(lpBitmapName);
    std::string name(wname.begin(), wname.end());

    LOG_INFO << "[User32] LoadBitmapW: " << name << std::endl;

    // Use FindResourceW path - for now convert and use A version logic
    // RT_BITMAP = 2
    void* hResInfo = FindResourceW(hInstance, lpBitmapName, (const wchar_t*)(uintptr_t)2);
    if (!hResInfo) {
        LOG_INFO << "[User32] LoadBitmapW: Resource not found" << std::endl;
        return nullptr;
    }

    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) {
        LOG_INFO << "[User32] LoadBitmapW: Failed to load resource" << std::endl;
        return nullptr;
    }

    uint32_t resSize = SizeofResource(hInstance, hResInfo);
    uint8_t* bmpData = guest::ptr((uintptr_t)hResData);
    if (!bmpData) return nullptr;
    return CreateBitmapFromDIBPtr(bmpData, resSize, createDIBSection);
}

void* LoadBitmapA(void* hInstance, const char* lpBitmapName) {
    return LoadBitmapResourceA(hInstance, lpBitmapName, false);
}

void* LoadBitmapW(void* hInstance, const wchar_t* lpBitmapName) {
    return LoadBitmapResourceW(hInstance, lpBitmapName, false);
}

// LR_LOADFROMFILE bitmap: a .bmp file is BITMAPFILEHEADER (14 bytes) + packed DIB.
void PrefetchCdFolderFor(const std::string& hostPath);  // kernel32/Helpers.cpp

static void* LoadBitmapFromFileImpl(const std::string& guestPath, bool createDIBSection);

// FL_PERF: [LOADIMG] split of the first file loads into translate / read / decode.
static uint64_t s_loadImgTranslated = 0, s_loadImgRead = 0;

static void* LoadBitmapFromFile(const std::string& guestPath, bool createDIBSection = false) {
    static int s_traced = 0;
    const bool trace = PerfReportEnabled() && s_traced < 40;
    const uint64_t start = trace ? PerfNowNs() : 0;
    s_loadImgTranslated = s_loadImgRead = 0;
    void* result = LoadBitmapFromFileImpl(guestPath, createDIBSection);
    if (trace) {
        ++s_traced;
        const uint64_t end = PerfNowNs();
        const uint64_t t = s_loadImgTranslated ? s_loadImgTranslated : start, r = s_loadImgRead ? s_loadImgRead : t;
        fprintf(stderr, "[LOADIMG] %.0f us: translate=%.0f read=%.0f decode=%.0f %s\n", (end - start) / 1e3,
                (t - start) / 1e3, (r - t) / 1e3, (end - r) / 1e3, guestPath.c_str());
    }
    return result;
}

static void* LoadBitmapFromFileImpl(const std::string& guestPath, bool createDIBSection) {
    std::string hostPath = guest::host_path(guestPath);
    if (PerfReportEnabled()) s_loadImgTranslated = PerfNowNs();
    std::vector<uint8_t> data;
    {
        FILE* f = fopen(hostPath.c_str(), "rb");
        if (!f) {
            LOG_INFO << "[User32] LoadImage LR_LOADFROMFILE: cannot open " << hostPath << std::endl;
            return nullptr;
        }
        // One read of the whole file (sized up front), not 64 KB appends.
        if (fseek(f, 0, SEEK_END) == 0) {
            const long fileSize = ftell(f);
            if (fileSize > 0) data.resize((size_t)fileSize);
            fseek(f, 0, SEEK_SET);
        }
        data.resize(fread(data.data(), 1, data.size(), f));
        if (data.empty()) {
            uint8_t buf[65536];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
        }
        fclose(f);
    }
    if (PerfReportEnabled()) s_loadImgRead = PerfNowNs();

    if (data.size() < 14 + 12 || data[0] != 'B' || data[1] != 'M') {
        LOG_INFO << "[User32] LoadImage LR_LOADFROMFILE: not a BMP file " << hostPath << std::endl;
        return nullptr;
    }

    // Rebuild the packed DIB so pixels sit right after the header and color
    // table even when bfOffBits leaves a gap (CreateBitmapFromDIBPtr assumes none).
    uint32_t offBits = *(const uint32_t*)(data.data() + 10);
    uint32_t headerSize = *(const uint32_t*)(data.data() + 14);
    uint16_t bpp = 0;
    uint32_t colorsUsed = 0;
    if (headerSize == 12) {
        bpp = *(const uint16_t*)(data.data() + 14 + 10);
    } else if (headerSize >= 40 && data.size() >= 14 + 40) {
        bpp = *(const uint16_t*)(data.data() + 14 + 14);
        colorsUsed = *(const uint32_t*)(data.data() + 14 + 32);
    }
    uint32_t colorTableSize = 0;
    if (bpp <= 8) colorTableSize = (colorsUsed ? colorsUsed : (1u << bpp)) * (headerSize == 12 ? 3u : 4u);
    size_t dibHeaderEnd = 14 + (size_t)headerSize + colorTableSize;

    if (offBits > dibHeaderEnd && offBits < data.size() && dibHeaderEnd <= data.size()) {
        std::vector<uint8_t> packed(data.begin() + 14, data.begin() + dibHeaderEnd);
        packed.insert(packed.end(), data.begin() + offBits, data.end());
        return CreateBitmapFromDIBPtr(packed.data(), (uint32_t)packed.size(), createDIBSection);
    }
    return CreateBitmapFromDIBPtr(data.data() + 14, (uint32_t)(data.size() - 14), createDIBSection);
}

static uint32_t StretchedDibSectionCopy(uint32_t src, int cx, int cy); // below

// LoadImage's cx/cy: the bitmap is stretched to the size asked for, which can
// differ from the resource's own (a program may ask for width and height
// swapped; honoring the request keeps its later blits in bounds).
static void* ResizeLoadedBitmap(void* handle, int cx, int cy) {
    if (!handle) return nullptr;
    auto it = Gdi32::s_bitmaps.find((uint32_t)(uintptr_t)handle);
    if (it == Gdi32::s_bitmaps.end()) return nullptr;
    auto& bmp = it->second;
    if (cx < 0 || cy < 0) {
        Gdi32::DeleteObject(handle);
        return nullptr;
    }
    const int width = cx ? cx : bmp.width;
    const int height = cy ? cy : bmp.height;
    if (width == bmp.width && height == bmp.height) return handle;
    // A DIB section's pixels live in guest memory in its own format.
    if (bmp.guestBitsAddr) {
        const uint32_t copy = StretchedDibSectionCopy((uint32_t)(uintptr_t)handle, width, height);
        Gdi32::DeleteObject(handle);
        return (void*)(uintptr_t)copy;
    }

    std::vector<uint8_t> pixels((size_t)width * height * 4);
    for (int y = 0; y < height; ++y) {
        const int srcY = (int)((int64_t)y * bmp.height / height);
        for (int x = 0; x < width; ++x) {
            const int srcX = (int)((int64_t)x * bmp.width / width);
            memcpy(&pixels[((size_t)y * width + x) * 4],
                   &bmp.pixels[((size_t)srcY * bmp.width + srcX) * 4], 4);
        }
    }
    bmp.width = width;
    bmp.height = height;
    bmp.pixels = std::move(pixels);
    return handle;
}

void* LoadImageA(void* hInst, const char* name, uint32_t type, int cx, int cy, uint32_t fuLoad) {
    uint32_t id = 0;
    std::string nameStr;
    if ((uintptr_t)name < 0x10000) {
        id = (uint32_t)(uintptr_t)name;
        nameStr = "MAKEINTRESOURCE(" + std::to_string(id) + ")";
    } else {
        nameStr = guest::read_string(name);
    }

    LOG_INFO << "[User32] LoadImageA: " << nameStr << " Type=" << type << " Size=" << cx << "x" << cy
             << " fuLoad=0x" << std::hex << fuLoad << std::dec << std::endl;

    const bool createDIBSection = (fuLoad & 0x2000) != 0; // LR_CREATEDIBSECTION

    // LR_LOADFROMFILE = 0x10: name is a file path, hInst is ignored.
    if ((fuLoad & 0x10) && type == 0 && id == 0) {
        return ResizeLoadedBitmap(LoadBitmapFromFile(nameStr, createDIBSection), cx, cy);
    }

    // IMAGE_BITMAP = 0, IMAGE_ICON = 1, IMAGE_CURSOR = 2
    if (type == 0) {
        return ResizeLoadedBitmap(LoadBitmapResourceA(hInst, name, createDIBSection), cx, cy);
    }
    if (type == 1) {
        // IMAGE_ICON - use LoadIconA to actually load it
        return (void*)(uintptr_t)LoadIconA(hInst, name);
    }
    if (type == 2) return (void*)(uintptr_t)LoadCursorA(hInst, name);
    return nullptr;
}

void* LoadImageW(void* hInst, const wchar_t* name, uint32_t type, int cx, int cy, uint32_t fuLoad) {
    uint32_t id = 0;
    if ((uintptr_t)name < 0x10000) id = (uint32_t)(uintptr_t)name;

    LOG_INFO << "[User32] LoadImageW Type=" << type << " ID=" << id << " Size=" << cx << "x" << cy
             << " fuLoad=0x" << std::hex << fuLoad << std::dec << std::endl;

    const bool createDIBSection = (fuLoad & 0x2000) != 0; // LR_CREATEDIBSECTION

    if ((fuLoad & 0x10) && type == 0 && id == 0) {
        std::wstring wname = guest::read_wstring(name);
        return ResizeLoadedBitmap(LoadBitmapFromFile(std::string(wname.begin(), wname.end()), createDIBSection), cx, cy);
    }

    // IMAGE_BITMAP = 0, IMAGE_ICON = 1, IMAGE_CURSOR = 2
    if (type == 0) {
        return ResizeLoadedBitmap(LoadBitmapResourceW(hInst, name, createDIBSection), cx, cy);
    }
    if (type == 1) return LoadIconW(hInst, name);
    if (type == 2) return LoadCursorW(hInst, name);
    return nullptr;
}

int LoadIconA(void* hInstance, const char* lpIconName) {
    return (int)LoadIconInternal(hInstance, lpIconName, true);
}

void* LoadIconW(void* hInstance, const wchar_t* lpIconName) {
    if ((uintptr_t)lpIconName < 0x10000) {
        return (void*)(uintptr_t)LoadIconInternal(hInstance, (const char*)lpIconName, true);
    }
    std::wstring wname = guest::read_wstring(lpIconName);
    std::string nname(wname.begin(), wname.end());
    return (void*)(uintptr_t)LoadIconInternal(hInstance, nname.c_str(), true);
}

static int LoadSystemCursorHandle(void* hInstance, uintptr_t cursorId) {
    // Match Win16's 0xE000+ range for stock IDC_* cursors so they never
    // collide with low-numbered NE/PE custom cursor handles (e.g. handle 1).
    if (!hInstance && cursorId >= 32512 && cursorId < 32512 + 0x100) {
        return static_cast<int>(0xE000 + (cursorId - 32512));
    }
    return 0;
}

int LoadCursorA(void* hInstance, const char* lpCursorName) {
    int result = LoadSystemCursorHandle(hInstance, (uintptr_t)lpCursorName);
    if (result == 0) {
        result = (int)LoadIconInternal(hInstance, lpCursorName, true, true);
    }
    LOG_INFO << "[User32] LoadCursorA hInstance=0x" << std::hex << (uintptr_t)hInstance
              << " name=";
    if ((uintptr_t)lpCursorName < 0x10000) {
        LOG_INFO << "#" << (uintptr_t)lpCursorName;
    } else {
        const char* name = lpCursorName;
        {
            uint8_t* ptr = guest::ptr((uintptr_t)lpCursorName);
            if (ptr) name = (const char*)ptr;
        }
        LOG_INFO << "'" << name << "'";
    }
    LOG_INFO << std::dec << " -> 0x" << std::hex << result << std::dec << std::endl;
    return result;
}

void* LoadCursorW(void* hInstance, const wchar_t* lpCursorName) {
    if ((uintptr_t)lpCursorName < 0x10000) {
        if (int sysHandle = LoadSystemCursorHandle(hInstance, (uintptr_t)lpCursorName)) {
            return (void*)(uintptr_t)sysHandle;
        }
        return (void*)(uintptr_t)LoadIconInternal(hInstance, (const char*)lpCursorName, true, true);
    }
    std::wstring wname = guest::read_wstring(lpCursorName);
    std::string nname(wname.begin(), wname.end());
    return (void*)(uintptr_t)LoadIconInternal(hInstance, nname.c_str(), true, true);
}

static void* LoadCursorFromFilePath(const std::string& guestPath) {
    if (guestPath.empty()) return nullptr;
    std::string hostPath = guest::host_path(guestPath);

    std::ifstream file(hostPath, std::ios::binary | std::ios::ate);
    if (!file.is_open()) {
        LOG_INFO << "[User32] LoadCursorFromFile failed to open: " << guestPath << " -> " << hostPath << std::endl;
        return nullptr;
    }
    const std::streamsize fileSize = file.tellg();
    if (fileSize < 22) return nullptr; // ICONDIR (6) + 1 ICONDIRENTRY (16)
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> data((size_t)fileSize);
    if (!file.read((char*)data.data(), fileSize)) return nullptr;

    // Standard .cur (idType == 2) or .ico (idType == 1)
    uint16_t reserved = *(const uint16_t*)(data.data() + 0);
    uint16_t idType   = *(const uint16_t*)(data.data() + 2);
    uint16_t idCount  = *(const uint16_t*)(data.data() + 4);
    if (reserved != 0 || (idType != 1 && idType != 2) || idCount == 0) return nullptr;
    if (data.size() < 6u + (size_t)idCount * 16u) return nullptr;

    // Pick the first entry whose DIB fits inside the file.
    for (uint16_t i = 0; i < idCount; ++i) {
        const uint8_t* entry = data.data() + 6 + (size_t)i * 16;
        uint16_t hotspotX = (idType == 2) ? *(const uint16_t*)(entry + 4) : 0;
        uint16_t hotspotY = (idType == 2) ? *(const uint16_t*)(entry + 6) : 0;
        uint32_t bytesInRes  = *(const uint32_t*)(entry + 8);
        uint32_t imageOffset = *(const uint32_t*)(entry + 12);
        if ((uint64_t)imageOffset + bytesInRes > data.size() || bytesInRes < 40) continue;

        // IconFromResourceBits(..., cursor=true) expects 4-byte hotspot + DIB.
        std::vector<uint8_t> resBuf(4 + bytesInRes);
        *(uint16_t*)(resBuf.data() + 0) = hotspotX;
        *(uint16_t*)(resBuf.data() + 2) = hotspotY;
        std::memcpy(resBuf.data() + 4, data.data() + imageOffset, bytesInRes);
        uint32_t handle = IconFromResourceBits(resBuf.data(), (uint32_t)resBuf.size(), true);
        if (handle) {
            LOG_INFO << "[User32] LoadCursorFromFile: " << guestPath << " -> 0x" << std::hex << handle << std::dec << std::endl;
            return (void*)(uintptr_t)handle;
        }
    }
    return nullptr;
}

void* LoadCursorFromFileA(const char* lpFileName) {
    return LoadCursorFromFilePath(guest::read_string(lpFileName));
}

void* LoadCursorFromFileW(const wchar_t* lpFileName) {
    std::wstring wname = guest::read_wstring(lpFileName);
    return LoadCursorFromFilePath(std::string(wname.begin(), wname.end()));
}

int DrawIcon(void* hdc, int X, int Y, void* hIcon) {
    return DrawIconEx(hdc, X, Y, hIcon, 0, 0, 0, nullptr, 3); // DI_NORMAL = 3
}

int DrawIconEx(void* hdc, int xLeft, int yTop, void* hIcon, int cxWidth, int cyWidth, uint32_t istepIfAniCur, void* hbrFlickerFreeDraw, uint32_t diFlags) {
    LOG_INFO << "[User32] DrawIconEx hdc=" << hdc << " pos=" << xLeft << "," << yTop << " size=" << cxWidth << "x" << cyWidth << " hIcon=" << hIcon << std::endl;
    uint32_t dcHandle = (uint32_t)(uintptr_t)hdc;
    auto it = Gdi32::s_deviceContexts.find(dcHandle);
    if (it == Gdi32::s_deviceContexts.end()) return 0;

    uint32_t iconHandle = (uint32_t)(uintptr_t)hIcon;
    const Gdi32::GdiBitmap* bmp = Gdi32::GetGdiBitmap(iconHandle);
    if (!bmp || bmp->pixels.empty()) return 1; // Return success but draw nothing if empty

    if (s_desktop) {
        int devX = xLeft;
        int devY = yTop;
        // Logical to device units (simplified)
        devX = devX - it->second.windowOrgX + it->second.viewportOrgX;
        devY = devY - it->second.windowOrgY + it->second.viewportOrgY;

        DrawCmd cmd;
        cmd.type = DrawCmd::BITMAP;
        cmd.x = devX;
        cmd.y = devY;
        cmd.w = (cxWidth == 0) ? bmp->width : cxWidth;
        cmd.h = (cyWidth == 0) ? bmp->height : cyWidth;
        cmd.bitmapWidth = bmp->width;
        cmd.bitmapHeight = bmp->height;
        cmd.bitmapData = bmp->pixels;
        LOG_INFO << "[User32] WindowBitmapCmd source=DrawIconEx hwnd=0x"
                 << std::hex << it->second.targetWindow << std::dec
                 << " pos=(" << devX << "," << devY << ") size=" << cmd.w << "x" << cmd.h
                 << " bmp=" << bmp->width << "x" << bmp->height
                 << " icon=0x" << std::hex << iconHandle << std::dec
                 << std::endl;
        s_desktop->AddDrawCmd(it->second.targetWindow, cmd, it->second.isWindowDC);
    }
    return 1;
}

int DrawStateA(void* hDC, void* hBrush, void* lpOutputFunc, uint32_t lData, uint32_t wData, int x, int y, int cx, int cy, uint32_t st) {
    uint32_t opcode = st & 0xF;
    if (opcode == 1 || opcode == 2) { // DST_TEXT, DST_PREFIXTEXT
        RECT rc = { x, y, x + (cx ? cx : 1), y + (cy ? cy : 1) };
        uint32_t dtFlags = DT_NOCLIP;
        if (opcode == 1) dtFlags |= DT_NOPREFIX;
        if (st & 0x400) dtFlags |= DT_RIGHT; // DSS_RIGHT
        uint32_t esp = 0;
        esp = guest::stack_pointer();
        uint32_t rectAddr = (esp - 16) & ~0xF;
        guest::wr32(rectAddr, rc.left);
        guest::wr32(rectAddr + 4, rc.top);
        guest::wr32(rectAddr + 8, rc.right);
        guest::wr32(rectAddr + 12, rc.bottom);
        return Gdi32::DrawTextA(hDC, (const char*)(uintptr_t)lData, wData ? (int)wData : -1, (void*)(uintptr_t)rectAddr, dtFlags);
    }
    return 0;
}

int DrawStateW(void* hDC, void* hBrush, void* lpOutputFunc, uint32_t lData, uint32_t wData, int x, int y, int cx, int cy, uint32_t st) {
    uint32_t opcode = st & 0xF;
    if (opcode == 1 || opcode == 2) { // DST_TEXT, DST_PREFIXTEXT
        RECT rc = { x, y, x + (cx ? cx : 1), y + (cy ? cy : 1) };
        uint32_t dtFlags = DT_NOCLIP;
        if (opcode == 1) dtFlags |= DT_NOPREFIX;
        if (st & 0x400) dtFlags |= DT_RIGHT;
        uint32_t esp = 0;
        esp = guest::stack_pointer();
        uint32_t rectAddr = (esp - 16) & ~0xF;
        guest::wr32(rectAddr, rc.left);
        guest::wr32(rectAddr + 4, rc.top);
        guest::wr32(rectAddr + 8, rc.right);
        guest::wr32(rectAddr + 12, rc.bottom);
        return Gdi32::DrawTextW(hDC, (const wchar_t*)(uintptr_t)lData, wData ? (int)wData : -1, (void*)(uintptr_t)rectAddr, dtFlags);
    }
    return 0;
}

int DrawTextExA(void* hdc, char* lpchText, int cchText, void* lprc, uint32_t dwDTFormat, void* lpDTParams) {
    if (!Gdi32::s_deviceContexts.count((uint32_t)(uintptr_t)hdc)) {
        guest::set_last_error(6 /* ERROR_INVALID_HANDLE */);
        return 0;
    }
    // Guest DRAWTEXTPARAMS is five DWORDs. Reject invalid sizes before drawing
    // or modifying either the rectangle or uiLengthDrawn.
    if (lpDTParams && (!guest::ptr((uintptr_t)lpDTParams) ||
                       guest::rd32((uintptr_t)lpDTParams) != 20)) return 0;
    if (lpDTParams) {
        int result = 0;
        if (Gdi32::TtDrawText(hdc, lpchText, cchText, lprc, dwDTFormat, false, result, lpDTParams)) return result;
    }
    return Gdi32::DrawTextA(hdc, lpchText, cchText, lprc, dwDTFormat);
}

int DrawTextExW(void* hdc, wchar_t* lpchText, int cchText, void* lprc, uint32_t dwDTFormat, void* lpDTParams) {
    // Nonempty Unicode input with zero count precedes parameter validation on XP.
    if (cchText == 0 && lpchText) {
        const uint8_t* first = guest::ptr((uintptr_t)lpchText);
        if (first && (first[0] || first[1]))
            return Gdi32::DrawTextW(hdc, lpchText, cchText, lprc, dwDTFormat);
    }
    if (lpDTParams && (!guest::ptr((uintptr_t)lpDTParams) ||
                       guest::rd32((uintptr_t)lpDTParams) != 20)) return 0;
    if (lpDTParams) {
        int result = 0;
        if (Gdi32::TtDrawText(hdc, lpchText, cchText, lprc, dwDTFormat, true, result, lpDTParams)) return result;
    }
    return Gdi32::DrawTextW(hdc, lpchText, cchText, lprc, dwDTFormat);
}

int DrawFrameControl(void* hdc, void* lprc, uint32_t dt, uint32_t dtFlags) {
    if (!lprc) return 1;
    GuestPtr<int32_t> grc((uint32_t)(uintptr_t)lprc);
    int left = grc[0], top = grc[1], right = grc[2], bottom = grc[3];
    int cx = right - left, cy = bottom - top;
    int shrt = (cx < cy) ? cx : cy; // shorter dimension

    bool pushed = (dtFlags & DFCS_PUSHED) != 0;
    bool checked = (dtFlags & DFCS_CHECKED) != 0;
    bool flat = (dtFlags & DFCS_FLAT) != 0;
    bool mono = (dtFlags & DFCS_MONO) != 0;

    uint32_t edgeFlags = BF_RECT | BF_MIDDLE | (mono ? BF_MONO : BF_SOFT);
    if (flat || pushed || checked) {
        edgeFlags |= BF_SOFT;
    }

    switch (dt) {
    case DFC_BUTTON: {
        uint32_t btnType = dtFlags & 0xFF;
        if (btnType == DFCS_BUTTONPUSH) {
            uint32_t edge = (pushed || checked) ? EDGE_SUNKEN : EDGE_RAISED;
            DrawEdge(hdc, lprc, edge, edgeFlags);
            if (checked) {
                // Checked state: fill interior with checked pattern
                RECT inner = { left + 2, top + 2, right - 2, bottom - 2 };
                FillRect(hdc, &inner, GetSysColorBrush(COLOR_BTNFACE));
            }
            return 1;
        }
        DrawEdge(hdc, lprc, EDGE_SUNKEN, BF_RECT | BF_SOFT);
        return 1;
    }
    case DFC_SCROLL: {
        uint32_t edge = pushed ? EDGE_SUNKEN : EDGE_RAISED;
        DrawEdge(hdc, lprc, edge, edgeFlags);
        int cx0 = left + (cx - shrt) / 2, cy0 = top + (cy - shrt) / 2;
        switch (dtFlags & 0x1F) {
        case DFCS_SCROLLUP:
        case DFCS_SCROLLCOMBOBOX:
            Gdi32::MoveToEx(hdc, cx0 + shrt / 2, cy0 + shrt * 2 / 10, nullptr);
            Gdi32::LineTo(hdc, cx0 + shrt / 2 - 4, cy0 + shrt * 6 / 10);
            Gdi32::LineTo(hdc, cx0 + shrt / 2 + 4, cy0 + shrt * 6 / 10);
            Gdi32::LineTo(hdc, cx0 + shrt / 2, cy0 + shrt * 2 / 10);
            break;
        case DFCS_SCROLLDOWN:
            Gdi32::MoveToEx(hdc, cx0 + shrt / 2, cy0 + shrt * 8 / 10, nullptr);
            Gdi32::LineTo(hdc, cx0 + shrt / 2 - 4, cy0 + shrt * 4 / 10);
            Gdi32::LineTo(hdc, cx0 + shrt / 2 + 4, cy0 + shrt * 4 / 10);
            Gdi32::LineTo(hdc, cx0 + shrt / 2, cy0 + shrt * 8 / 10);
            break;
        case DFCS_SCROLLLEFT:
            Gdi32::MoveToEx(hdc, cx0 + shrt * 2 / 10, cy0 + shrt / 2, nullptr);
            Gdi32::LineTo(hdc, cx0 + shrt * 6 / 10, cy0 + shrt / 2 - 4);
            Gdi32::LineTo(hdc, cx0 + shrt * 6 / 10, cy0 + shrt / 2 + 4);
            Gdi32::LineTo(hdc, cx0 + shrt * 2 / 10, cy0 + shrt / 2);
            break;
        case DFCS_SCROLLRIGHT:
            Gdi32::MoveToEx(hdc, cx0 + shrt * 8 / 10, cy0 + shrt / 2, nullptr);
            Gdi32::LineTo(hdc, cx0 + shrt * 4 / 10, cy0 + shrt / 2 - 4);
            Gdi32::LineTo(hdc, cx0 + shrt * 4 / 10, cy0 + shrt / 2 + 4);
            Gdi32::LineTo(hdc, cx0 + shrt * 8 / 10, cy0 + shrt / 2);
            break;
        case DFCS_SCROLLSIZEGRIP:
        case DFCS_SCROLLSIZEGRIPRIGHT:
            for (int i = 0; i < 3; i++) {
                int sx = right - 4 - i * 4;
                int sy = bottom - 3 - i * 4;
                Gdi32::MoveToEx(hdc, sx, sy + 4, nullptr);
                Gdi32::LineTo(hdc, sx + 4, sy + 4);
                Gdi32::MoveToEx(hdc, sx, sy, nullptr);
                Gdi32::LineTo(hdc, sx, sy + 4);
            }
            break;
        }
        return 1;
    }
    case DFC_CAPTION: {
        uint32_t edge = pushed ? EDGE_SUNKEN : EDGE_RAISED;
        DrawEdge(hdc, lprc, edge, edgeFlags);
        // Caption symbols via line drawing
        uint32_t capType = dtFlags & 0xF;
        int mx = left + cx / 2, my = top + cy / 2;
        int hs = (shrt < 12) ? 2 : 4;
        if (capType == DFCS_CAPTIONCLOSE) {
            // X symbol
            Gdi32::MoveToEx(hdc, mx - hs, my - hs, nullptr);
            Gdi32::LineTo(hdc, mx + hs, my + hs);
            Gdi32::MoveToEx(hdc, mx + hs, my - hs, nullptr);
            Gdi32::LineTo(hdc, mx - hs, my + hs);
        } else if (capType == DFCS_CAPTIONMIN) {
            // Underscore
            Gdi32::MoveToEx(hdc, mx - hs, my + hs / 2, nullptr);
            Gdi32::LineTo(hdc, mx + hs, my + hs / 2);
        } else if (capType == DFCS_CAPTIONMAX || capType == DFCS_CAPTIONRESTORE) {
            // Square
            Gdi32::MoveToEx(hdc, mx - hs, my - hs, nullptr);
            Gdi32::LineTo(hdc, mx + hs, my - hs);
            Gdi32::LineTo(hdc, mx + hs, my + hs);
            Gdi32::LineTo(hdc, mx - hs, my + hs);
            Gdi32::LineTo(hdc, mx - hs, my - hs);
        }
        return 1;
    }
    case DFC_MENU: {
        uint32_t menuType = dtFlags & 0x1F;
        int mx = left + cx / 2, my = top + cy / 2;
        if (menuType == DFCS_MENUCHECK) {
            // Checkmark ✓
            Gdi32::MoveToEx(hdc, mx - 3, my, nullptr);
            Gdi32::LineTo(hdc, mx - 1, my + 4);
            Gdi32::LineTo(hdc, mx + 4, my - 2);
        } else if (menuType == DFCS_MENUBULLET) {
            // Bullet • — simple diamond
            Gdi32::MoveToEx(hdc, mx - 2, my, nullptr);
            Gdi32::LineTo(hdc, mx, my - 2);
            Gdi32::LineTo(hdc, mx + 2, my);
            Gdi32::LineTo(hdc, mx, my + 2);
            Gdi32::LineTo(hdc, mx - 2, my);
        }
        return 1;
    }
    default:
        return 1;
    }
}

int DrawEdge(void* hdc, void* qrc, uint32_t edge, uint32_t grfFlags) {
    if (!qrc) return 0;

    // Read RECT from guest memory
    GuestPtr<int32_t> grc((uint32_t)(uintptr_t)qrc);
    int32_t left = grc[0], top = grc[1], right = grc[2], bottom = grc[3];

    // Only MM_TEXT supported
    if (Gdi32::GetMapMode(hdc) != 1) return 1; // MM_TEXT = 1

    bool sunken = (edge & BDR_SUNKENOUTER) || (edge & BDR_SUNKENINNER);
    bool mono   = (grfFlags & BF_MONO) != 0;
    bool diag   = (grfFlags & BF_DIAGONAL) != 0;

    if (diag) {
        // Diagonal edge: used for bevels (BF_DIAGONAL flag).
        // Full implementation draws the inner and outer lines at 45 degrees.
        return 1;
    }

    int topOuter, topInner, leftOuter, leftInner;
    int botOuter, botInner, rightOuter, rightInner;

    if (mono) {
        topOuter = topInner = leftOuter = leftInner = COLOR_WINDOWFRAME;
        botOuter = botInner = rightOuter = rightInner = COLOR_WINDOWFRAME;
    } else if (sunken) {
        topOuter = leftOuter = COLOR_BTNSHADOW;
        topInner = leftInner = COLOR_3DDKSHADOW;
        botOuter = rightOuter = COLOR_BTNHIGHLIGHT;
        botInner = rightInner = COLOR_3DLIGHT;
    } else {
        // Raised (default) or etched
        topOuter = leftOuter = COLOR_3DLIGHT;
        topInner = leftInner = COLOR_BTNHIGHLIGHT;
        botOuter = rightOuter = COLOR_BTNSHADOW;
        botInner = rightInner = COLOR_3DDKSHADOW;
    }

    // Helper: write temp RECT to guest stack and call FillRect with sys color brush
    auto drawEdgeStrip = [&](int L, int T, int R, int B, int sysColorIdx) {
        if (L >= R || T >= B) return;
        void* brush = GetSysColorBrush(sysColorIdx);
        uint32_t esp = 0;
        esp = guest::stack_pointer();
        uint32_t tempRect = (esp - 16) & ~0xF;
        guest::wr32(tempRect + 0, L);
        guest::wr32(tempRect + 4, T);
        guest::wr32(tempRect + 8, R);
        guest::wr32(tempRect + 12, B);
        FillRect(hdc, (void*)(uintptr_t)tempRect, brush);
    };

    // Draw outer edges (1px strips)
    if (grfFlags & BF_TOP)    drawEdgeStrip(left, top, right, top + 1, topOuter);
    if (grfFlags & BF_LEFT)   drawEdgeStrip(left, top, left + 1, bottom, leftOuter);
    if (grfFlags & BF_BOTTOM) drawEdgeStrip(left, bottom - 1, right, bottom, botOuter);
    if (grfFlags & BF_RIGHT)  drawEdgeStrip(right - 1, top, right, bottom, rightOuter);

    // Draw inner edges (1px strips offset by 1)
    if (grfFlags & BF_TOP)    drawEdgeStrip(left + 1, top + 1, right - 1, top + 2, topInner);
    if (grfFlags & BF_LEFT)   drawEdgeStrip(left + 1, top + 1, left + 2, bottom - 1, leftInner);
    if (grfFlags & BF_BOTTOM) drawEdgeStrip(left + 1, bottom - 2, right - 1, bottom - 1, botInner);
    if (grfFlags & BF_RIGHT)  drawEdgeStrip(right - 2, top + 1, right - 1, bottom - 1, rightInner);

    // BF_MIDDLE: fill interior between edges with face color
    if ((grfFlags & BF_MIDDLE) && (edge & BDR_OUTER || edge & BDR_INNER)) {
        void* fillBrush = GetSysColorBrush(mono ? COLOR_WINDOW : COLOR_BTNFACE);
        uint32_t esp = 0;
        esp = guest::stack_pointer();
        uint32_t tempRect = (esp - 24) & ~0xF;
        guest::wr32(tempRect + 0, left + 2);
        guest::wr32(tempRect + 4, top + 2);
        guest::wr32(tempRect + 8, right - 2);
        guest::wr32(tempRect + 12, bottom - 2);
        FillRect(hdc, (void*)(uintptr_t)tempRect, fillBrush);
    }

    // BF_ADJUST: shrink the guest rect by edge width (2px per side)
    if (grfFlags & BF_ADJUST) {
        if (grfFlags & BF_LEFT)   grc[0] += 2;
        if (grfFlags & BF_RIGHT)  grc[2] -= 2;
        if (grfFlags & BF_TOP)    grc[1] += 2;
        if (grfFlags & BF_BOTTOM) grc[3] -= 2;
    }

    return 1;
}

int DrawCaption(void* hwnd, void* hdc, const void* lprc, uint32_t dt) { return 1; }

int GrayStringA(void* hdc, void* hBrush, void* lpOutputFunc, const char* lpData, int nCount, int X, int Y, int nWidth, int nHeight) {
    std::string text;
    if (lpData && (uintptr_t)lpData >= 0x10000) {
        text = guest::read_string(lpData);
    }
    if (nCount > 0 && (int)text.size() > nCount) {
        text.resize(nCount);
    }

    LOG_INFO << "[User32] GrayStringA text='" << text << "' x=" << X << " y=" << Y << " w=" << nWidth << " h=" << nHeight << std::endl;

    if (!text.empty()) {
        Gdi32::TextOutA(hdc, X, Y, text.c_str(), (int)text.length());
    }
    return 1;
}

int GrayStringW(void* hDC, void* hBrush, void* lpOutputFunc, uint32_t lpData, int nCount, int x, int y, int nWidth, int nHeight) { return 0; }

long TabbedTextOutA(void* hdc, int x, int y, const char* lpString, int c, int nTabPositions, const int* lpnTabStopPositions, int nTabOrigin) {
    if (uint32_t r = 0; Gdi32::TtTabbedText(hdc, x, y, lpString, c, nTabPositions, lpnTabStopPositions, nTabOrigin, false, true, r)) return (long)r;
    (void)nTabPositions;
    (void)lpnTabStopPositions;
    (void)nTabOrigin;
    LOG_INFO << "[User32] TabbedTextOutA x=" << x << " y=" << y << " len=" << c << std::endl;
    return Gdi32::TextOutA(hdc, x, y, lpString, c);
}

long TabbedTextOutW(void* hdc, int x, int y, const wchar_t* lpString, int c, int nTabPositions, const int* lpnTabStopPositions, int nTabOrigin) {
    if (uint32_t r = 0; Gdi32::TtTabbedText(hdc, x, y, lpString, c, nTabPositions, lpnTabStopPositions, nTabOrigin, true, true, r)) return (long)r;
    (void)nTabPositions;
    (void)lpnTabStopPositions;
    (void)nTabOrigin;
    LOG_INFO << "[User32] TabbedTextOutW x=" << x << " y=" << y << " len=" << c << std::endl;
    return Gdi32::TextOutW(hdc, x, y, lpString, c);
}

int PaintDesktop(void* hdc) { return 1; }

// Icon from an AND mask (1bpp) and an XOR plane in device-dependent format, both
// with WORD-aligned rows, top row first (as GetBitmapBits returns them). Stored
// as a 32bpp bitmap that DrawIconEx draws. Delphi's TIcon builds its handle this
// way; a NULL return raised EOutOfResources with whatever GetLastError held.
void* CreateIcon(void* hInstance, int nWidth, int nHeight, uint8_t cPlanes, uint8_t cBitsPixel, const uint8_t* lpbANDbits, const uint8_t* lpbXORbits) {
    (void)hInstance;
    const int bpp = (int)cPlanes * (int)cBitsPixel;
    if (nWidth <= 0 || nHeight <= 0 || nWidth > 1024 || nHeight > 1024 ||
        (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return nullptr;
    }
    const size_t andPitch = (size_t)((nWidth + 15) / 16) * 2;
    const size_t xorPitch = (size_t)((nWidth * bpp + 15) / 16) * 2;
    const uint8_t* andBits = lpbANDbits ? guest::ptr((uintptr_t)lpbANDbits) : nullptr;
    const uint8_t* xorBits = lpbXORbits ? guest::ptr((uintptr_t)lpbXORbits) : nullptr;
    if (!andBits || !xorBits ||
        !guest::ptr((uintptr_t)lpbANDbits + andPitch * nHeight - 1) ||
        !guest::ptr((uintptr_t)lpbXORbits + xorPitch * nHeight - 1)) {
        guest::set_last_error(ERROR_INVALID_PARAMETER);
        return nullptr;
    }

    Gdi32::GdiBitmap bmp{};
    bmp.handle = Gdi32::AllocBitmapHandle();
    bmp.width = nWidth;
    bmp.height = nHeight;
    bmp.bpp = 32;
    bmp.topDown = true;
    bmp.pixels.resize((size_t)nWidth * nHeight * 4);
    for (int y = 0; y < nHeight; ++y) {
        const uint8_t* row = xorBits + (size_t)y * xorPitch;
        for (int x = 0; x < nWidth; ++x) {
            uint8_t r = 0, g = 0, b = 0;
            switch (bpp) {
                case 1: { const uint8_t c = ((row[x / 8] >> (7 - (x & 7))) & 1) ? 255 : 0; r = g = b = c; break; }
                case 4: { const uint8_t v = (row[x / 2] >> ((x & 1) ? 0 : 4)) & 0xF; r = g = b = (uint8_t)(v * 17); break; }
                case 8: r = g = b = row[x]; break; // no palette here: grey ramp
                case 16: {
                    const uint16_t v = (uint16_t)(row[x * 2] | (row[x * 2 + 1] << 8)); // RGB565
                    r = (uint8_t)(((v >> 11) & 0x1F) * 255 / 31);
                    g = (uint8_t)(((v >> 5) & 0x3F) * 255 / 63);
                    b = (uint8_t)((v & 0x1F) * 255 / 31);
                    break;
                }
                case 24: b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2]; break;
                case 32: b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2]; break;
            }
            const bool masked = (andBits[(size_t)y * andPitch + x / 8] >> (7 - (x & 7))) & 1;
            uint8_t* px = bmp.pixels.data() + ((size_t)y * nWidth + x) * 4;
            px[0] = b; px[1] = g; px[2] = r;
            // AND=1 with a black XOR pixel is transparent; AND=1 with colour would
            // invert the screen, approximated by drawing the colour.
            px[3] = (masked && !(r | g | b)) ? 0 : 255;
        }
    }
    const uint32_t handle = bmp.handle;
    Gdi32::s_bitmaps[handle] = std::move(bmp);
    LOG_INFO << "[User32] CreateIcon " << nWidth << "x" << nHeight << " bpp=" << bpp
             << " -> 0x" << std::hex << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}

void* CreateIconFromResource(void* presbits, uint32_t dwResSize, int fIcon, uint32_t dwVer) {
    return CreateIconFromResourceEx(presbits, dwResSize, fIcon, dwVer, 0, 0, 0);
}

void* CreateIconFromResourceEx(void* presbits, uint32_t dwResSize, int fIcon, uint32_t dwVer, int cxDesired, int cyDesired, uint32_t Flags) {
    (void)dwVer; (void)cxDesired; (void)cyDesired; (void)Flags;
    if (!presbits) return nullptr;
    const uint8_t* bits = guest::ptr((uintptr_t)presbits);
    uint32_t handle = IconFromResourceBits(bits, dwResSize, !fIcon);
    LOG_INFO << "[User32] CreateIconFromResourceEx size=" << dwResSize << " fIcon=" << fIcon
             << " -> 0x" << std::hex << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}

// ============================================================
// Bitmap copies (CopyImage, LoadImage sizing) and icon objects.
// ============================================================
namespace {

constexpr uint32_t kBmiBytes = 40 + 256 * 4; // BITMAPINFOHEADER + a full colour table

// Guest memory for the GDI calls below, which take guest pointers.
struct GuestScratch {
    uint32_t addr = 0;
    explicit GuestScratch(uint32_t size) {
        addr = (uint32_t)(uintptr_t)VirtualAlloc(nullptr, size ? size : 1, 0x3000, 0x04);
    }
    ~GuestScratch() { if (addr) VirtualFree((void*)(uintptr_t)addr, 0, 0x8000); }
    uint8_t* Ptr(uint32_t off = 0) const { return addr ? guest::ptr(addr + off) : nullptr; }
};

struct ScreenDC {
    void* hdc = GetDC(nullptr);
    ~ScreenDC() { if (hdc) ReleaseDC(nullptr, hdc); }
};

// A bitmap's pixels as a DIB: BITMAPINFOHEADER and colour table, then
// bottom-up rows padded to DWORDs.
struct RawImage {
    int width = 0, height = 0, bpp = 0;
    bool dib = false;
    std::vector<uint8_t> info; // kBmiBytes
    std::vector<uint8_t> bits;
    uint32_t Pitch() const { return (uint32_t)(((uint64_t)width * bpp + 31) / 32 * 4); }
};

enum class CopyKind { Dib, MonoDdb, ScreenDdb };

bool BitmapSize(uint32_t hbmp, int& w, int& h, int& bpp, bool& dib) {
    GuestScratch obj(24);
    uint8_t* p = obj.Ptr();
    if (!p || Gdi32::GetObjectA((void*)(uintptr_t)hbmp, 24, (void*)(uintptr_t)obj.addr) < 24) return false;
    w = *(int32_t*)(p + 4);
    h = *(int32_t*)(p + 8);
    bpp = *(uint16_t*)(p + 16) * *(uint16_t*)(p + 18);
    dib = *(uint32_t*)(p + 20) != 0;
    if (h < 0) h = -h;
    return w > 0 && h > 0;
}

// Reads `hbmp` at `bpp` (0: its own depth) with its colour table.
bool ReadBitmap(uint32_t hbmp, RawImage& out, int bpp = 0) {
    int w = 0, h = 0, ownBpp = 0;
    bool dib = false;
    if (!BitmapSize(hbmp, w, h, ownBpp, dib)) return false;
    if (!bpp) bpp = ownBpp;
    if (bpp == 15) bpp = 16;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) bpp = 32;
    out.width = w;
    out.height = h;
    out.bpp = bpp;
    out.dib = dib;
    const uint32_t bitsSize = out.Pitch() * (uint32_t)h;
    GuestScratch s(kBmiBytes + bitsSize);
    uint8_t* bmi = s.Ptr();
    if (!bmi) return false;
    memset(bmi, 0, kBmiBytes);
    *(uint32_t*)(bmi + 0) = 40;
    *(int32_t*)(bmi + 4) = w;
    *(int32_t*)(bmi + 8) = h;
    *(uint16_t*)(bmi + 12) = 1;
    *(uint16_t*)(bmi + 14) = (uint16_t)bpp;
    ScreenDC dc;
    if (Gdi32::GetDIBits(dc.hdc, (void*)(uintptr_t)hbmp, 0, (uint32_t)h, (void*)(uintptr_t)(s.addr + kBmiBytes),
                               (void*)(uintptr_t)s.addr, 0) != h)
        return false;
    bmi = s.Ptr();
    out.info.assign(bmi, bmi + kBmiBytes);
    const uint8_t* bits = s.Ptr(kBmiBytes);
    out.bits.assign(bits, bits + bitsSize);
    return true;
}

uint32_t GetRawPixel(const uint8_t* row, int x, int bpp) {
    switch (bpp) {
    case 1: return (row[x >> 3] >> (7 - (x & 7))) & 1u;
    case 4: return (row[x >> 1] >> ((x & 1) ? 0 : 4)) & 0xFu;
    case 8: return row[x];
    case 16: return (uint32_t)row[x * 2] | ((uint32_t)row[x * 2 + 1] << 8);
    case 24: return (uint32_t)row[x * 3] | ((uint32_t)row[x * 3 + 1] << 8) | ((uint32_t)row[x * 3 + 2] << 16);
    default: return (uint32_t)row[x * 4] | ((uint32_t)row[x * 4 + 1] << 8) | ((uint32_t)row[x * 4 + 2] << 16) |
                    ((uint32_t)row[x * 4 + 3] << 24);
    }
}

void PutRawPixel(uint8_t* row, int x, int bpp, uint32_t v) {
    switch (bpp) {
    case 1: { const uint8_t bit = (uint8_t)(0x80u >> (x & 7)); row[x >> 3] = v ? (row[x >> 3] | bit) : (row[x >> 3] & ~bit); break; }
    case 4: { const int sh = (x & 1) ? 0 : 4; row[x >> 1] = (uint8_t)((row[x >> 1] & ~(0xF << sh)) | ((v & 0xF) << sh)); break; }
    case 8: row[x] = (uint8_t)v; break;
    case 16: row[x * 2] = (uint8_t)v; row[x * 2 + 1] = (uint8_t)(v >> 8); break;
    case 24: row[x * 3] = (uint8_t)v; row[x * 3 + 1] = (uint8_t)(v >> 8); row[x * 3 + 2] = (uint8_t)(v >> 16); break;
    default: memcpy(row + x * 4, &v, 4); break;
    }
}

// Stretches with the default stretch mode, BLACKONWHITE: a monochrome image
// ANDs the pixels each destination pixel replaces (black wins); other depths
// take the source pixel under the destination pixel's centre.
RawImage Stretch(const RawImage& src, int dw, int dh) {
    RawImage dst = src;
    dst.width = dw;
    dst.height = dh;
    dst.bits.assign((size_t)dst.Pitch() * dh, 0);
    const int sw = src.width, sh = src.height, bpp = src.bpp;
    for (int y = 0; y < dh; ++y) {
        uint8_t* drow = dst.bits.data() + (size_t)(dh - 1 - y) * dst.Pitch();
        for (int x = 0; x < dw; ++x) {
            uint32_t v;
            if (bpp == 1) {
                const int x0 = (int)((int64_t)x * sw / dw), y0 = (int)((int64_t)y * sh / dh);
                const int x1 = std::max(x0 + 1, (int)((int64_t)(x + 1) * sw / dw));
                const int y1 = std::max(y0 + 1, (int)((int64_t)(y + 1) * sh / dh));
                v = 1;
                for (int sy = y0; sy < y1 && sy < sh; ++sy)
                    for (int sx = x0; sx < x1 && sx < sw; ++sx)
                        v &= GetRawPixel(src.bits.data() + (size_t)(sh - 1 - sy) * src.Pitch(), sx, 1);
            } else {
                const int sx = std::min(sw - 1, (int)((int64_t)(2 * x + 1) * sw / (2 * dw)));
                const int sy = std::min(sh - 1, (int)((int64_t)(2 * y + 1) * sh / (2 * dh)));
                v = GetRawPixel(src.bits.data() + (size_t)(sh - 1 - sy) * src.Pitch(), sx, bpp);
            }
            PutRawPixel(drow, x, bpp, v);
        }
    }
    return dst;
}

uint32_t CreateFromRaw(const RawImage& img, CopyKind kind) {
    GuestScratch s(kBmiBytes + (uint32_t)img.bits.size() + 4);
    uint8_t* p = s.Ptr();
    if (!p) return 0;
    memcpy(p, img.info.data(), kBmiBytes);
    *(int32_t*)(p + 4) = img.width;
    *(int32_t*)(p + 8) = img.height;
    *(uint16_t*)(p + 12) = 1;
    *(uint16_t*)(p + 14) = (uint16_t)img.bpp;
    *(uint32_t*)(p + 16) = 0; // BI_RGB
    *(uint32_t*)(p + 20) = (uint32_t)img.bits.size();
    *(uint32_t*)(p + 32) = 0; // biClrUsed: a full table follows
    memcpy(s.Ptr(kBmiBytes), img.bits.data(), img.bits.size());
    const uint32_t bmiAddr = s.addr, bitsAddr = s.addr + kBmiBytes;
    const uint32_t ppvAddr = bitsAddr + (uint32_t)img.bits.size();
    ScreenDC dc;
    uint32_t h = 0;
    if (kind == CopyKind::Dib) {
        h = (uint32_t)(uintptr_t)Gdi32::CreateDIBSection(dc.hdc, (void*)(uintptr_t)bmiAddr, 0,
                                                               (void**)(uintptr_t)ppvAddr, nullptr, 0);
        const uint32_t dibBits = h ? guest::rd32(ppvAddr) : 0;
        uint8_t* dstBits = dibBits ? guest::ptr(dibBits) : nullptr;
        if (dstBits) memcpy(dstBits, s.Ptr(kBmiBytes), img.bits.size());
        return h;
    }
    h = (uint32_t)(uintptr_t)(kind == CopyKind::MonoDdb
                                  ? Gdi32::CreateBitmap(img.width, img.height, 1, 1, nullptr)
                                  : Gdi32::CreateCompatibleBitmap(dc.hdc, img.width, img.height));
    if (h) Gdi32::SetDIBits(dc.hdc, (void*)(uintptr_t)h, 0, (uint32_t)img.height, (void*)(uintptr_t)bitsAddr,
                                  (void*)(uintptr_t)bmiAddr, 0);
    return h;
}

// A new bitmap with `src`'s pixels stretched to cx x cy (0 keeps that side).
uint32_t CopyBitmapAs(uint32_t src, int cx, int cy, CopyKind kind) {
    RawImage raw;
    if (!ReadBitmap(src, raw)) return 0;
    const int dw = cx > 0 ? cx : raw.width, dh = cy > 0 ? cy : raw.height;
    if (dw != raw.width || dh != raw.height) raw = Stretch(raw, dw, dh);
    return CreateFromRaw(raw, kind);
}

// CopyImage's choice of result for IMAGE_BITMAP: LR_CREATEDIBSECTION keeps the
// depth in a DIB section; otherwise LR_MONOCHROME, a monochrome source (a DDB,
// or a DIB whose two colours are black and white) gives a monochrome DDB, and
// anything else a DDB of the display's depth.
CopyKind BitmapCopyKind(const RawImage& raw, uint32_t flags) {
    if (flags & 0x2000u) return CopyKind::Dib;                 // LR_CREATEDIBSECTION
    if (flags & 0x0001u) return CopyKind::MonoDdb;             // LR_MONOCHROME
    if (raw.bpp != 1) return CopyKind::ScreenDdb;
    if (!raw.dib) return CopyKind::MonoDdb;
    const uint32_t c0 = *(const uint32_t*)(raw.info.data() + 40) & 0x00FFFFFFu;
    const uint32_t c1 = *(const uint32_t*)(raw.info.data() + 44) & 0x00FFFFFFu;
    return (c0 == 0 && c1 == 0x00FFFFFFu) ? CopyKind::MonoDdb : CopyKind::ScreenDdb;
}

// Icons and cursors made from bitmaps (CreateIconIndirect, CopyImage). The
// handle is also a 32bpp bitmap in Gdi32::s_bitmaps, which DrawIconEx and the cursor
// renderer draw; the icon keeps its own copies of the colour and mask bitmaps
// for GetIconInfo.
struct IconObject {
    bool isIcon = true;
    int hotX = 0, hotY = 0;
    uint32_t color = 0; // 0: monochrome icon, the mask holds AND over XOR
    uint32_t mask = 0;
};
std::unordered_map<uint32_t, IconObject> s_iconObjects;

uint32_t BuildIconSurface(uint32_t color, uint32_t mask, int hotX, int hotY) {
    RawImage andBits, xorBits;
    if (!ReadBitmap(mask, andBits, 1)) return 0;
    const int w = andBits.width;
    const int h = color ? andBits.height : andBits.height / 2;
    if (w <= 0 || h <= 0) return 0;
    if (color && !ReadBitmap(color, xorBits, 32)) return 0;
    Gdi32::GdiBitmap bmp{};
    bmp.handle = Gdi32::AllocBitmapHandle();
    bmp.width = w;
    bmp.height = h;
    bmp.bpp = 32;
    bmp.topDown = true;
    bmp.hotspotX = hotX;
    bmp.hotspotY = hotY;
    bmp.pixels.resize((size_t)w * h * 4);
    for (int y = 0; y < h; ++y) {
        // Mask rows are bottom-up: the AND half is the top of a monochrome mask.
        const uint8_t* andRow = andBits.bits.data() + (size_t)(andBits.height - 1 - y) * andBits.Pitch();
        const uint8_t* monoXorRow = color ? nullptr : andBits.bits.data() + (size_t)(h - 1 - y) * andBits.Pitch();
        const uint8_t* xorRow = color ? xorBits.bits.data() + (size_t)(h - 1 - y) * xorBits.Pitch() : nullptr;
        for (int x = 0; x < w && (!color || x < xorBits.width); ++x) {
            uint32_t rgb = xorRow ? GetRawPixel(xorRow, x, 32) & 0x00FFFFFFu
                                  : (GetRawPixel(monoXorRow, x, 1) ? 0x00FFFFFFu : 0u);
            const bool transparent = GetRawPixel(andRow, x, 1) && rgb == 0;
            // AND=1 with a coloured XOR pixel inverts the screen; drawn as the colour.
            memcpy(bmp.pixels.data() + ((size_t)y * w + x) * 4, &rgb, 4);
            bmp.pixels[((size_t)y * w + x) * 4 + 3] = transparent ? 0 : 255;
        }
    }
    const uint32_t handle = bmp.handle;
    Gdi32::s_bitmaps[handle] = std::move(bmp);
    return handle;
}

// A new icon or cursor from colour and mask bitmaps, stretched to cx x cy
// (0 keeps the size). The caller keeps its bitmaps.
uint32_t CreateIconObject(bool isIcon, int hotX, int hotY, uint32_t color, uint32_t mask, int cx, int cy) {
    int mw = 0, mh = 0, mbpp = 0, cw = 0, ch = 0, cbpp = 0;
    bool dib = false;
    if (!BitmapSize(mask, mw, mh, mbpp, dib)) return 0;
    if (color && !BitmapSize(color, cw, ch, cbpp, dib)) return 0;
    const int w = color ? cw : mw, h = color ? ch : mh / 2;
    if (w <= 0 || h <= 0) return 0;
    const int tw = cx > 0 ? cx : w, th = cy > 0 ? cy : h;
    IconObject obj;
    obj.isIcon = isIcon;
    obj.hotX = isIcon ? tw / 2 : (int)((int64_t)hotX * tw / w);
    obj.hotY = isIcon ? th / 2 : (int)((int64_t)hotY * th / h);
    obj.mask = CopyBitmapAs(mask, tw, color ? th : th * 2, CopyKind::MonoDdb);
    obj.color = color ? CopyBitmapAs(color, tw, th, CopyKind::ScreenDdb) : 0;
    const uint32_t handle = (obj.mask && (!color || obj.color)) ? BuildIconSurface(obj.color, obj.mask, obj.hotX, obj.hotY) : 0;
    if (!handle) {
        if (obj.mask) Gdi32::DeleteObject((void*)(uintptr_t)obj.mask);
        if (obj.color) Gdi32::DeleteObject((void*)(uintptr_t)obj.color);
        return 0;
    }
    s_iconObjects[handle] = obj;
    return handle;
}

// Colour and mask bitmaps for an icon this file did not build (resource icons
// and cursors): from the 32bpp surface, transparent pixels masked.
bool SynthesizeIconBitmaps(uint32_t hIcon, uint32_t& color, uint32_t& mask) {
    auto it = Gdi32::s_bitmaps.find(hIcon);
    if (it == Gdi32::s_bitmaps.end() || it->second.pixels.empty() || it->second.bpp != 32) return false;
    const Gdi32::GdiBitmap& bmp = it->second;
    RawImage c, m;
    c.width = m.width = bmp.width;
    c.height = m.height = bmp.height;
    c.bpp = 32;
    m.bpp = 1;
    c.info.assign(kBmiBytes, 0);
    m.info.assign(kBmiBytes, 0);
    *(uint32_t*)(c.info.data()) = *(uint32_t*)(m.info.data()) = 40;
    *(uint32_t*)(m.info.data() + 44) = 0x00FFFFFFu;
    c.bits.assign((size_t)c.Pitch() * c.height, 0);
    m.bits.assign((size_t)m.Pitch() * m.height, 0);
    for (int y = 0; y < bmp.height; ++y) {
        const int srcY = bmp.topDown ? y : bmp.height - 1 - y;
        uint8_t* crow = c.bits.data() + (size_t)(bmp.height - 1 - y) * c.Pitch();
        uint8_t* mrow = m.bits.data() + (size_t)(bmp.height - 1 - y) * m.Pitch();
        for (int x = 0; x < bmp.width; ++x) {
            const uint8_t* px = bmp.pixels.data() + ((size_t)srcY * bmp.width + x) * 4;
            const bool transparent = px[3] == 0;
            PutRawPixel(crow, x, 32, transparent ? 0u : ((uint32_t)px[0] | (px[1] << 8) | (px[2] << 16)));
            PutRawPixel(mrow, x, 1, transparent ? 1u : 0u);
        }
    }
    color = CreateFromRaw(c, CopyKind::ScreenDdb);
    mask = CreateFromRaw(m, CopyKind::MonoDdb);
    if (color && mask) return true;
    if (color) Gdi32::DeleteObject((void*)(uintptr_t)color);
    if (mask) Gdi32::DeleteObject((void*)(uintptr_t)mask);
    return false;
}

void FreeIconObject(uint32_t handle) {
    auto it = s_iconObjects.find(handle);
    if (it == s_iconObjects.end()) return;
    if (it->second.mask) Gdi32::DeleteObject((void*)(uintptr_t)it->second.mask);
    if (it->second.color) Gdi32::DeleteObject((void*)(uintptr_t)it->second.color);
    s_iconObjects.erase(it);
    Gdi32::s_bitmaps.erase(handle);
}

uint32_t CopyIconObject(uint32_t src, bool isIcon, int cx, int cy) {
    auto it = s_iconObjects.find(src);
    if (it != s_iconObjects.end()) {
        const IconObject obj = it->second;
        return CreateIconObject(obj.isIcon, obj.hotX, obj.hotY, obj.color, obj.mask, cx, cy);
    }
    uint32_t color = 0, mask = 0;
    if (!SynthesizeIconBitmaps(src, color, mask)) return 0;
    const Gdi32::GdiBitmap& bmp = Gdi32::s_bitmaps[src];
    const uint32_t copy = CreateIconObject(isIcon, bmp.hotspotX, bmp.hotspotY, color, mask, cx, cy);
    Gdi32::DeleteObject((void*)(uintptr_t)color);
    Gdi32::DeleteObject((void*)(uintptr_t)mask);
    return copy;
}

} // namespace

// Stretched copy of a loaded DIB section (LoadImage with a size).
static uint32_t StretchedDibSectionCopy(uint32_t src, int cx, int cy) {
    return CopyBitmapAs(src, cx, cy, CopyKind::Dib);
}

// ICONINFO { BOOL fIcon; DWORD xHotspot; DWORD yHotspot; HBITMAP hbmMask; HBITMAP hbmColor; }.
// An icon's hot spot is its centre; a NULL hbmColor makes a monochrome icon
// whose mask is twice as tall (AND above XOR).
void* CreateIconIndirect(void* piconinfo) {
    if (!piconinfo || !guest::ptr((uintptr_t)piconinfo + 19)) {
        guest::set_last_error(87); // ERROR_INVALID_PARAMETER
        return nullptr;
    }
    const uint32_t at = (uint32_t)(uintptr_t)piconinfo;
    const bool isIcon = guest::rd32(at) != 0;
    const uint32_t mask = guest::rd32(at + 12), color = guest::rd32(at + 16);
    if (!mask || !Gdi32::s_bitmaps.count(mask) || (color && !Gdi32::s_bitmaps.count(color))) {
        guest::set_last_error(87);
        return nullptr;
    }
    const uint32_t handle = CreateIconObject(isIcon, (int)guest::rd32(at + 4), (int)guest::rd32(at + 8), color, mask, 0, 0);
    LOG_INFO << "[User32] CreateIconIndirect fIcon=" << isIcon << " mask=0x" << std::hex << mask << " color=0x" << color
             << " -> 0x" << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}

// Monochrome cursor from AND/XOR planes (rows WORD aligned, top row first),
// stored as a 32bpp bitmap that Desktop::RenderCursor draws. KQ7 builds every
// cursor this way; returning NULL left SetCursor(0) and no cursor at all.
void* CreateCursor(void* hInstance, int xHotSpot, int yHotSpot, int nWidth, int nHeight, const void* lpANDbitPlane, const void* lpXORbitPlane) {
    if (nWidth <= 0 || nHeight <= 0 || nWidth > 256 || nHeight > 256) return nullptr;
    const uint8_t* andBits = guest::ptr((uintptr_t)lpANDbitPlane);
    const uint8_t* xorBits = guest::ptr((uintptr_t)lpXORbitPlane);
    if (!andBits || !xorBits) return nullptr;

    const size_t pitch = (size_t)((nWidth + 15) / 16) * 2;
    Gdi32::GdiBitmap bmp{};
    bmp.handle = Gdi32::AllocBitmapHandle();
    bmp.width = nWidth;
    bmp.height = nHeight;
    bmp.bpp = 32;
    bmp.topDown = true;
    bmp.hotspotX = xHotSpot;
    bmp.hotspotY = yHotSpot;
    bmp.pixels.resize((size_t)nWidth * nHeight * 4);
    for (int y = 0; y < nHeight; ++y) {
        for (int x = 0; x < nWidth; ++x) {
            const size_t at = (size_t)y * pitch + x / 8;
            const int bit = 7 - (x & 7);
            const bool a = (andBits[at] >> bit) & 1;
            const bool o = (xorBits[at] >> bit) & 1;
            uint8_t* px = bmp.pixels.data() + ((size_t)y * nWidth + x) * 4;
            // AND=1 XOR=0 transparent; AND=0 → XOR picks black/white;
            // AND=1 XOR=1 inverts the screen, approximated as white.
            const uint8_t c = o ? 255 : 0;
            px[0] = c; px[1] = c; px[2] = c;
            px[3] = (a && !o) ? 0 : 255;
        }
    }
    const uint32_t handle = bmp.handle;
    Gdi32::s_bitmaps[handle] = std::move(bmp);
    LOG_INFO << "[User32] CreateCursor " << nWidth << "x" << nHeight << " hot=(" << xHotSpot << ","
             << yHotSpot << ") -> 0x" << std::hex << handle << std::dec << std::endl;
    // Diagnostic: mask picture. '.' transparent (AND=1 XOR=0), '#' black,
    // 'o' white (AND=0), '~' screen invert (AND=1 XOR=1).
    for (int y = 0; y < nHeight && y < 64; ++y) {
        std::string row;
        for (int x = 0; x < nWidth && x < 64; ++x) {
            const size_t at = (size_t)y * pitch + x / 8;
            const int bit = 7 - (x & 7);
            const bool a = (andBits[at] >> bit) & 1;
            const bool o = (xorBits[at] >> bit) & 1;
            row += a ? (o ? '~' : '.') : (o ? 'o' : '#');
        }
        LOG_INFO << "[User32] CreateCursor mask " << row << std::endl;
    }
    return (void*)(uintptr_t)handle;
}

int DestroyIcon(void* hIcon) {
    FreeIconObject((uint32_t)(uintptr_t)hIcon);
    return 1;
}

// Fills ICONINFO with new copies of the icon's colour and mask bitmaps; the
// caller deletes them.
int GetIconInfo(void* hIcon, void* piconinfo) {
    const uint32_t handle = (uint32_t)(uintptr_t)hIcon;
    if (!piconinfo || !guest::ptr((uintptr_t)piconinfo + 19)) {
        guest::set_last_error(87);
        return 0;
    }
    bool isIcon = true;
    int hotX = 0, hotY = 0;
    uint32_t color = 0, mask = 0;
    if (auto it = s_iconObjects.find(handle); it != s_iconObjects.end()) {
        isIcon = it->second.isIcon;
        hotX = it->second.hotX;
        hotY = it->second.hotY;
        mask = CopyBitmapAs(it->second.mask, 0, 0, CopyKind::MonoDdb);
        color = it->second.color ? CopyBitmapAs(it->second.color, 0, 0, CopyKind::ScreenDdb) : 0;
        if (!mask || (it->second.color && !color)) {
            if (mask) Gdi32::DeleteObject((void*)(uintptr_t)mask);
            if (color) Gdi32::DeleteObject((void*)(uintptr_t)color);
            guest::set_last_error(8); // ERROR_NOT_ENOUGH_MEMORY
            return 0;
        }
    } else if (SynthesizeIconBitmaps(handle, color, mask)) {
        const Gdi32::GdiBitmap& bmp = Gdi32::s_bitmaps[handle];
        hotX = bmp.hotspotX;
        hotY = bmp.hotspotY;
        isIcon = !hotX && !hotY && !bmp.cursorResourceBytes;
    } else {
        guest::set_last_error(1402); // ERROR_INVALID_CURSOR_HANDLE
        return 0;
    }
    const uint32_t at = (uint32_t)(uintptr_t)piconinfo;
    guest::wr32(at, isIcon ? 1u : 0u);
    guest::wr32(at + 4, (uint32_t)hotX);
    guest::wr32(at + 8, (uint32_t)hotY);
    guest::wr32(at + 12, mask);
    guest::wr32(at + 16, color);
    return 1;
}

int DestroyCursor(void* hCursor) {
    const uint32_t handle = (uint32_t)(uintptr_t)hCursor;
    // Never the one on screen, which Windows also refuses to destroy.
    if (handle == s_currentCursorHandle) return 1;
    if (s_iconObjects.count(handle)) {
        FreeIconObject(handle);
        return 1;
    }
    // Cursors CreateCursor made (resource cursors use handle 1).
    if (handle >= 0x3000 && handle < 0x5000) {
        auto it = Gdi32::s_bitmaps.find(handle);
        if (it != Gdi32::s_bitmaps.end() && it->second.bpp == 32 && !it->second.guestBitsAddr)
            Gdi32::s_bitmaps.erase(it);
    }
    return 1;
}

// Icons this module built get a real copy; shared resource icons are returned as they are.
void* CopyIcon(void* hIcon) {
    const uint32_t handle = (uint32_t)(uintptr_t)hIcon;
    if (auto it = s_iconObjects.find(handle); it != s_iconObjects.end())
        return (void*)(uintptr_t)CopyIconObject(handle, it->second.isIcon, 0, 0);
    return hIcon;
}

void* CopyImage(void* hImage, uint32_t uType, int cxDesired, int cyDesired, uint32_t fuFlags) {
    const uint32_t src = (uint32_t)(uintptr_t)hImage;
    constexpr uint32_t kCopyReturnOrg = 0x0004, kCopyDeleteOrg = 0x0008, kDefaultSize = 0x0040;
    uint32_t result = 0;
    if (uType == 0) { // IMAGE_BITMAP
        RawImage raw;
        if (!Gdi32::s_bitmaps.count(src) || !ReadBitmap(src, raw)) {
            guest::set_last_error(6); // ERROR_INVALID_HANDLE
            return nullptr;
        }
        const CopyKind kind = BitmapCopyKind(raw, fuFlags);
        const int dw = cxDesired > 0 ? cxDesired : raw.width, dh = cyDesired > 0 ? cyDesired : raw.height;
        const bool sameKind = (kind == CopyKind::Dib) == raw.dib && (kind != CopyKind::MonoDdb || raw.bpp == 1);
        if ((fuFlags & kCopyReturnOrg) && sameKind && dw == raw.width && dh == raw.height) return hImage;
        if (dw != raw.width || dh != raw.height) raw = Stretch(raw, dw, dh);
        result = CreateFromRaw(raw, kind);
        if (result && (fuFlags & kCopyDeleteOrg)) Gdi32::DeleteObject(hImage);
    } else if (uType == 1 || uType == 2) { // IMAGE_ICON, IMAGE_CURSOR
        int cx = cxDesired, cy = cyDesired;
        if (fuFlags & kDefaultSize) {
            if (!cx) cx = 32; // SM_CXICON / SM_CXCURSOR
            if (!cy) cy = 32;
        }
        result = CopyIconObject(src, uType == 1, cx, cy);
        if (!result) {
            guest::set_last_error(1402); // ERROR_INVALID_CURSOR_HANDLE
            return nullptr;
        }
        if (fuFlags & kCopyDeleteOrg) FreeIconObject(src);
    } else {
        guest::set_last_error(87);
        return nullptr;
    }
    LOG_INFO << "[User32] CopyImage 0x" << std::hex << src << " type=" << std::dec << uType << " " << cxDesired << "x"
             << cyDesired << " flags=0x" << std::hex << fuFlags << " -> 0x" << result << std::dec << std::endl;
    return (void*)(uintptr_t)result;
}

static uint32_t PrivateExtractIconsImpl(const char* name, int nIconIndex, int cxIcon, int cyIcon, void* phicon, void* piconid, uint32_t nIcons, uint32_t flags) {
    (void)nIconIndex; (void)cyIcon; (void)flags;
    if (!name || !*name) return 0xFFFFFFFFu;
    std::string lower(name);
    for (char& c : lower) c = (char)std::tolower((unsigned char)c);
    uint32_t total = 1;
    if (lower.find("shell32") != std::string::npos) total = 10;
    if (!phicon) return total;
    if (nIcons == 0) return 0;
    if (((uint32_t)cxIcon >> 16) != 0 && (nIcons & 1)) return 0;
    uint32_t count = std::min(nIcons, total);
    for (uint32_t i = 0; i < count; ++i) {
        guest::wr32((uint32_t)(uintptr_t)phicon + i * 4, 0x5000u + i);
        if (piconid) guest::wr32((uint32_t)(uintptr_t)piconid + i * 4, i + 1);
    }
    return count;
}

uint32_t PrivateExtractIconsA(const char* szFileName, int nIconIndex, int cxIcon, int cyIcon, void* phicon, void* piconid, uint32_t nIcons, uint32_t flags) {
    const char* name = (szFileName) ? (const char*)guest::ptr((uint32_t)(uintptr_t)szFileName) : nullptr;
    return PrivateExtractIconsImpl(name, nIconIndex, cxIcon, cyIcon, phicon, piconid, nIcons, flags);
}

uint32_t PrivateExtractIconsW(const wchar_t* szFileName, int nIconIndex, int cxIcon, int cyIcon, void* phicon, void* piconid, uint32_t nIcons, uint32_t flags) {
    const uint32_t addr = (uint32_t)(uintptr_t)szFileName;
    if (!addr) return 0xFFFFFFFFu;
    std::string narrow;
    for (uint32_t i = 0; ; ++i) {
        uint16_t ch = (uint16_t)(guest::rd32(addr + i * 2) & 0xFFFF);
        if (!ch) break;
        narrow.push_back((char)(ch & 0xFF));
    }
    return PrivateExtractIconsImpl(narrow.c_str(), nIconIndex, cxIcon, cyIcon, phicon, piconid, nIcons, flags);
}

void* GetResourceDirectory(void* hModule) {
    
    uintptr_t base = (uintptr_t)hModule;
    if (base == 0) base = g_image_base; // Default to main module
    
    // Read DOS Header
    uint8_t* dosPtr = guest::ptr(base);
    if (!dosPtr) return nullptr;
    
    PE_IMAGE_DOS_HEADER* dos = (PE_IMAGE_DOS_HEADER*)dosPtr;
    if (dos->e_magic != 0x5A4D) return nullptr; // 'MZ'
    
    // Read NT Headers
    PE_IMAGE_NT_HEADERS32* nt = (PE_IMAGE_NT_HEADERS32*)(dosPtr + dos->e_lfanew);
    if (nt->Signature != 0x00004550) return nullptr; // 'PE\0\0'
    
    // Get Resource Dir RVA (Index 2)
    uint32_t resRVA = nt->OptionalHeader.DataDirectory[2].VirtualAddress;
    if (resRVA == 0) return nullptr;
    
    return guest::ptr(base + resRVA);
}

void* FindResourceEntry(void* hModule, void* hResDir, uint32_t id, bool isIntResource) {
    if (!hResDir) return nullptr;
    
    PE_IMAGE_RESOURCE_DIRECTORY* dir = (PE_IMAGE_RESOURCE_DIRECTORY*)hResDir;
    PE_IMAGE_RESOURCE_DIRECTORY_ENTRY* entries = (PE_IMAGE_RESOURCE_DIRECTORY_ENTRY*)((uint8_t*)dir + sizeof(PE_IMAGE_RESOURCE_DIRECTORY));
    
    int count = dir->NumberOfNamedEntries + dir->NumberOfIdEntries;
    
    for (int i = 0; i < count; i++) {
        if (isIntResource) {
            // Looking for ID
            if (!(entries[i].Name & 0x80000000) && entries[i].Name == id) {
                return (void*)&entries[i];
            }
        } else {
            // Not supporting named resources for strings yet
        }
    }
    return nullptr;
}

uint32_t LoadIconInternal(void* hInstance, const char* lpIconName, bool searchGroup, bool cursor) {

    std::string name;
    bool isIntRes = ((uintptr_t)lpIconName < 0x10000);
    if (isIntRes) {
        name = "#" + std::to_string((uint32_t)(uintptr_t)lpIconName);
    } else {
        name = guest::read_string(lpIconName);
    }
    LOG_INFO << "[User32] LoadIconInternal: " << name << " hInstance=0x" << std::hex << (uintptr_t)hInstance << std::dec << " searchGroup=" << searchGroup << std::endl;

    // Handle System Icons (hInstance == NULL)
    if (hInstance == nullptr) {
        // IDI_APPLICATION = 32512, IDI_HAND=32513, IDI_QUESTION=32514, IDI_EXCLAMATION=32515, IDI_ASTERISK=32516
        return 1; 
    }

    if (searchGroup) {
        // Try RT_GROUP_ICON (14)
        void* hResInfo = FindResourceA(hInstance, lpIconName, (const char*)(uintptr_t)(cursor ? 12 : 14));
        if (hResInfo) {
            void* hResData = LoadResource(hInstance, hResInfo);
            if (hResData) {
                uint8_t* resData = guest::ptr((uintptr_t)hResData);
                if (resData) {
                    uint16_t type = *(uint16_t*)(resData + 2);
                    uint16_t count = *(uint16_t*)(resData + 4);
                    if (type == (cursor ? 2 : 1) && count > 0) {
                        // Take the first icon ID from the group
                        uint16_t iconId = *(uint16_t*)(resData + 6 + 12);
                        LOG_INFO << "[User32] LoadIconInternal: Found Icon ID " << iconId << " in group " << name << std::endl;
                        // RECURSE but searching only for bits (RT_ICON)
                        return LoadIconInternal(hInstance, (const char*)(uintptr_t)iconId, false, cursor);
                    }
                }
            }
        }
    }

    // Try RT_ICON (3)
    void* hResInfo = FindResourceA(hInstance, lpIconName, (const char*)(uintptr_t)(cursor ? 1 : 3));
    if (!hResInfo) {
        LOG_INFO << "[User32] LoadIconInternal: RT_ICON not found for " << name << std::endl;
        return 1;
    }

    void* hResData = LoadResource(hInstance, hResInfo);
    if (!hResData) return 1;

    const uint8_t* resBits = guest::ptr((uintptr_t)hResData);
    if (!resBits) return 1;
    uint32_t handle = IconFromResourceBits(resBits, SizeofResource(hInstance, hResInfo), cursor);
    return handle ? handle : 1;
}

// Icon/cursor image bits (BITMAPINFOHEADER + XOR + AND, as in RT_ICON or an
// .ico image entry) -> 32bpp Gdi32::GdiBitmap handle. Cursors carry a hotspot prefix.
uint32_t IconFromResourceBits(const uint8_t* resBits, uint32_t resSize, bool cursor) {
    if (!resBits) return 0;
    const uint8_t* bmpData = resBits;
    // RT_CURSOR starts with two WORD hotspot coordinates before the DIB.
    if (cursor) bmpData += 4;
    if (resSize && resSize < (cursor ? 4u : 0u) + 40u) return 0;
    if (*(const uint32_t*)bmpData < 40) return 0; // PNG-compressed or malformed

    // Parse BITMAPINFOHEADER (Icon bits)
    uint32_t headerSize = *(const uint32_t*)(bmpData);
    int32_t width = *(const int32_t*)(bmpData + 4);
    int32_t height = *(const int32_t*)(bmpData + 8);
    // For icons, height is usually doubled (XOR + AND mask). Real height is height/2.
    const bool hasDoubledHeight = cursor || height > width;
    if (hasDoubledHeight) height /= 2;

    uint16_t bpp = *(const uint16_t*)(bmpData + 14);
    uint32_t colorsUsed = *(const uint32_t*)(bmpData + 32);
    if (width <= 0 || height <= 0 || width > 256 || height > 256) return 0;

    LOG_INFO << "[User32] LoadIconInternal: " << width << "x" << height << " bpp=" << bpp << std::endl;

    uint32_t colorTableSize = 0;
    if (bpp <= 8) {
        colorTableSize = (colorsUsed ? colorsUsed : (1 << bpp)) * 4;
    }

    const uint8_t* pixelData = bmpData + headerSize + colorTableSize;
    const uint32_t* colorTable = (const uint32_t*)(bmpData + headerSize);
    int srcPitch = ((width * bpp + 31) / 32) * 4;
    const int maskPitch = ((width + 31) / 32) * 4;
    const uint8_t* andMask = pixelData + (size_t)srcPitch * height;
    const bool hasAndMask = bpp < 32 && hasDoubledHeight &&
        (!resSize || (size_t)(andMask - resBits) + (size_t)maskPitch * height <= resSize);

    // Create Gdi32::GdiBitmap
    uint32_t handle = Gdi32::AllocBitmapHandle();

    Gdi32::GdiBitmap bmp;
    bmp.handle = handle;
    bmp.width = width;
    bmp.height = height;
    bmp.bpp = 32;
    bmp.topDown = true; // host-side buffer is always stored top-down
    if (cursor) {
        bmp.hotspotX = *(const uint16_t*)resBits;
        bmp.hotspotY = *(const uint16_t*)(resBits + 2);
    }
    bmp.pixels.resize(width * height * 4);

    // Convert pixels (XOR mask)
    for (int y = 0; y < height; y++) {
        const uint8_t* srcRow = pixelData + (height - 1 - y) * srcPitch;
        uint8_t* dstRow = bmp.pixels.data() + y * width * 4;

        for (int x = 0; x < width; x++) {
            uint8_t r = 0, g = 0, b = 0, a = 255;
            if (bpp == 1) {
                const uint32_t color = colorTable[(srcRow[x / 8] >> (7 - x % 8)) & 1];
                b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
            } else if (bpp == 8) {
                uint8_t idx = srcRow[x];
                if (idx < (colorTableSize/4)) {
                    uint32_t color = colorTable[idx];
                    b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                }
            } else if (bpp == 4) {
                uint8_t idx = (x % 2 == 0) ? (srcRow[x/2] >> 4) : (srcRow[x/2] & 0x0F);
                if (idx < (colorTableSize/4)) {
                    uint32_t color = colorTable[idx];
                    b = color & 0xFF; g = (color >> 8) & 0xFF; r = (color >> 16) & 0xFF;
                }
            } else if (bpp == 32) {
                b = srcRow[x*4+0]; g = srcRow[x*4+1]; r = srcRow[x*4+2]; a = srcRow[x*4+3];
            }
            if (hasAndMask) {
                const uint8_t* maskRow = andMask + (size_t)(height - 1 - y) * maskPitch;
                if ((maskRow[x / 8] >> (7 - x % 8)) & 1) a = 0;
            }
            dstRow[x*4+0] = b; dstRow[x*4+1] = g; dstRow[x*4+2] = r; dstRow[x*4+3] = a;
        }
    }

    Gdi32::s_bitmaps[handle] = std::move(bmp);
    return handle;
}

uint32_t GetClassIconForWindow(uint32_t hwnd) {
    auto it = s_windowToClass.find(hwnd);
    if (it == s_windowToClass.end()) return 0;

    auto classIt = s_windowClasses.find(it->second);
    if (classIt == s_windowClasses.end()) return 0;

    return classIt->second.hIcon;
}

uint32_t GetClassSmallIconForWindow(uint32_t hwnd) {
    auto it = s_windowToClass.find(hwnd);
    if (it == s_windowToClass.end()) return 0;

    auto classIt = s_windowClasses.find(it->second);
    if (classIt == s_windowClasses.end()) return 0;

    const WindowClassInfo& info = classIt->second;
    return info.hIconSm != 0 ? info.hIconSm : info.hIcon;
}

void* FindWindowA(const char* lpClassName, const char* lpWindowName) {
    // Add safety checks and logging
    if (lpClassName && (uintptr_t)lpClassName < 0x10000) {
        LOG_INFO << "[User32] FindWindowA: Invalid ClassName ptr " << (void*)lpClassName << std::endl;
        return nullptr;
    }
    if (lpWindowName && (uintptr_t)lpWindowName < 0x10000) {
        LOG_INFO << "[User32] FindWindowA: Invalid WindowName ptr " << (void*)lpWindowName << std::endl;
        return nullptr;
    }

    std::string sClass = lpClassName ? guest::read_string(lpClassName) : "";
    std::string sTitle = lpWindowName ? guest::read_string(lpWindowName) : "";
    
    LOG_INFO << "[User32] FindWindowA Class=" << (lpClassName ? sClass : "NULL") << " Title=" << (lpWindowName ? sTitle : "NULL") << std::endl;
    
    if (!s_desktop) {
        LOG_ERROR << "[User32] FindWindowA: s_desktop is NULL" << std::endl;
        return nullptr;
    }

    // Iterate through all possible windows
    // Note: This is inefficient but safe for now. 
    // In the future we should expose an iterator from Desktop
    auto topLevelWindows = s_desktop->GetTopLevelWindows();
    LOG_INFO << "[User32] FindWindowA: Checking " << topLevelWindows.size() << " top-level windows" << std::endl;
    
    for (uint32_t h : topLevelWindows) {
         VirtualWindow* win = s_desktop->GetWindow(h);
         if (!win) {
             LOG_INFO << "[User32] FindWindowA: Window handle " << h << " returned NULL ptr" << std::endl;
             continue;
         }

         // LOG_INFO << "[User32] FindWindowA: Checking window " << h << " class='" << win->className << "' title='" << win->title << "'" << std::endl;

         bool matchClass = true;
         bool matchTitle = true;

         if (lpClassName) {
             if (win->className != sClass) matchClass = false;
         }

         if (lpWindowName) {
             if (win->title != sTitle) matchTitle = false;
         }
         
         if (matchClass && matchTitle) {
             LOG_INFO << "[User32] FindWindowA found handle " << h << std::endl;
             return (void*)(uintptr_t)h;
         }
    }
    
    if (s_desktop->IsRemote()) {
        uint32_t remote = s_desktop->RemoteFindWindow(0, 0, lpClassName ? &sClass : nullptr, lpWindowName ? &sTitle : nullptr);
        if (remote != 0) {
            LOG_INFO << "[User32] FindWindowA found remote handle 0x" << std::hex << remote << std::dec << std::endl;
            return (void*)(uintptr_t)remote;
        }
    }

    LOG_INFO << "[User32] FindWindowA: Window not found" << std::endl;
    return nullptr;
}

void* FindWindowW(const wchar_t* lpClassName, const wchar_t* lpWindowName) {
    std::wstring wClass = lpClassName ? guest::read_wstring(lpClassName) : L"";
    std::wstring wTitle = lpWindowName ? guest::read_wstring(lpWindowName) : L"";

    std::string sClass(wClass.begin(), wClass.end());
    std::string sTitle(wTitle.begin(), wTitle.end());

    LOG_INFO << "[User32] FindWindowW Class=" << (lpClassName ? sClass : "NULL") << " Title=" << (lpWindowName ? sTitle : "NULL") << std::endl;

    if (!s_desktop) return nullptr;

    // Search for window
    for (uint32_t h = 1; h < 2000; ++h) {
         VirtualWindow* win = s_desktop->GetWindow(h);
         if (!win) continue;
         if (win->parentHandle != 0) continue; // Only top-level windows

         bool matchClass = true;
         bool matchTitle = true;

         if (lpClassName) {
             // Simple string compare (case sensitive? FindWindow is usually case INsensitive, but let's do case sensitive for now or exact match)
             // Check against window class name
             std::string winClassA = win->className;
             if (winClassA != sClass) matchClass = false;
         }

         if (lpWindowName) {
             if (win->title != sTitle) matchTitle = false;
         }
         
         if (matchClass && matchTitle) {
             LOG_INFO << "[User32] FindWindowW found handle " << h << std::endl;
             return (void*)(uintptr_t)h;
         }
    }

    if (s_desktop->IsRemote()) {
        uint32_t remote = s_desktop->RemoteFindWindow(0, 0, lpClassName ? &sClass : nullptr, lpWindowName ? &sTitle : nullptr);
        if (remote != 0) {
            LOG_INFO << "[User32] FindWindowW found remote handle 0x" << std::hex << remote << std::dec << std::endl;
            return (void*)(uintptr_t)remote;
        }
    }

    return nullptr;
}

void* FindWindowExA(void* hWndParent, void* hWndChildAfter, const char* lpszClass, const char* lpszWindow) {
    std::string sClass = lpszClass ? guest::read_string(lpszClass) : "";
    std::string sTitle = lpszWindow ? guest::read_string(lpszWindow) : "";

    LOG_INFO << "[User32] FindWindowExA Parent=" << (uintptr_t)hWndParent << " ChildAfter=" << (uintptr_t)hWndChildAfter
              << " Class=" << (lpszClass ? sClass : "NULL") << " Title=" << (lpszWindow ? sTitle : "NULL") << std::endl;

    return FindWindowExImpl(hWndParent, hWndChildAfter, lpszClass ? &sClass : nullptr, lpszWindow ? &sTitle : nullptr);
}

void* FindWindowExW(void* hWndParent, void* hWndChildAfter, const wchar_t* lpszClass, const wchar_t* lpszWindow) {
    // A class "name" below 0x10000 is an atom; ReadGuestWString renders it as "atom:N".
    std::wstring wClass = lpszClass ? guest::read_wstring(lpszClass) : L"";
    std::wstring wTitle = lpszWindow ? guest::read_wstring(lpszWindow) : L"";
    std::string sClass(wClass.begin(), wClass.end());
    std::string sTitle(wTitle.begin(), wTitle.end());

    LOG_INFO << "[User32] FindWindowExW Parent=" << (uintptr_t)hWndParent << " ChildAfter=" << (uintptr_t)hWndChildAfter
              << " Class=" << (lpszClass ? sClass : "NULL") << " Title=" << (lpszWindow ? sTitle : "NULL") << std::endl;

    return FindWindowExImpl(hWndParent, hWndChildAfter, lpszClass ? &sClass : nullptr, lpszWindow ? &sTitle : nullptr);
}

void* FindWindowExImpl(void* hWndParent, void* hWndChildAfter, const std::string* cls, const std::string* title) {
    if (!s_desktop) return nullptr;

    uint32_t parentHandle = (uint32_t)(uintptr_t)hWndParent;
    uint32_t childAfterHandle = (uint32_t)(uintptr_t)hWndChildAfter;
    if (!Desktop::IsRemoteHwnd(parentHandle) && !Desktop::IsRemoteHwnd(childAfterHandle)) {
        bool foundChildAfter = (childAfterHandle == 0); // If no child-after specified, start matching immediately

        for (uint32_t h = 1; h < 2000; ++h) {
             VirtualWindow* win = s_desktop->GetWindow(h);
             if (!win) continue;
             
             // Check parent constraint
             if (parentHandle != 0) {
                 if (win->parentHandle != parentHandle) continue;
             } else {
                 if (win->parentHandle != 0) continue; // Only top-level windows if no parent specified
             }
             
             // Skip windows until we find the one to start searching after
             if (!foundChildAfter) {
                 if (h == childAfterHandle) {
                     foundChildAfter = true;
                 }
                 continue;
             }

             bool matchClass = true;
             bool matchTitle = true;

             if (cls) {
                 if (win->className != *cls) matchClass = false;
             }

             if (title) {
                 if (win->title != *title) matchTitle = false;
             }

             if (matchClass && matchTitle) {
                 LOG_INFO << "[User32] FindWindowEx found handle " << h << std::endl;
                 return (void*)(uintptr_t)h;
             }
        }
    }

    if (s_desktop->IsRemote()) {
        uint32_t remote = s_desktop->RemoteFindWindow(parentHandle, childAfterHandle, cls, title);
        if (remote != 0) {
            LOG_INFO << "[User32] FindWindowEx found remote handle 0x" << std::hex << remote << std::dec << std::endl;
            return (void*)(uintptr_t)remote;
        }
    }
    return nullptr;
}

namespace {

constexpr uint32_t FL_BI_RGB = 0;
constexpr uint32_t FL_BI_RLE8 = 1;
constexpr uint32_t FL_BI_RLE4 = 2;

static bool DecodeRleBitmapIndices(const uint8_t* src, size_t srcSize, int width, int height,
                                   uint32_t compression, std::vector<uint8_t>& out) {
    if (!src || width <= 0 || height <= 0) return false;
    if (compression != FL_BI_RLE8 && compression != FL_BI_RLE4) return false;

    out.assign((size_t)width * (size_t)height, 0);

    const uint8_t* ptr = src;
    const uint8_t* end = src + srcSize;
    int x = 0;
    int y = height - 1; // Compressed DIBs are bottom-up.

    auto writePixel = [&](uint8_t idx) {
        if (x >= 0 && x < width && y >= 0 && y < height) {
            out[(size_t)y * (size_t)width + (size_t)x] = idx;
        }
        ++x;
    };

    while (ptr < end && y >= 0) {
        if ((size_t)(end - ptr) < 2) return false;
        const uint8_t count = *ptr++;
        const uint8_t value = *ptr++;

        if (count != 0) {
            if (compression == FL_BI_RLE8) {
                for (uint32_t i = 0; i < count; ++i) writePixel(value);
            } else {
                const uint8_t hi = (value >> 4) & 0x0F;
                const uint8_t lo = value & 0x0F;
                for (uint32_t i = 0; i < count; ++i) writePixel((i & 1) ? lo : hi);
            }
            continue;
        }

        if (value == 0) {
            x = 0;
            --y;
            continue;
        }
        if (value == 1) {
            return true;
        }
        if (value == 2) {
            if ((size_t)(end - ptr) < 2) return false;
            x += *ptr++;
            y -= *ptr++;
            continue;
        }

        const uint32_t absCount = value;
        if (compression == FL_BI_RLE8) {
            if ((size_t)(end - ptr) < absCount) return false;
            for (uint32_t i = 0; i < absCount; ++i) writePixel(*ptr++);
            if (absCount & 1) {
                if (ptr >= end) return false;
                ++ptr;
            }
        } else {
            const uint32_t packedBytes = (absCount + 1) / 2;
            if ((size_t)(end - ptr) < packedBytes) return false;
            for (uint32_t i = 0; i < absCount; ++i) {
                const uint8_t packed = ptr[i / 2];
                writePixel((i & 1) ? (packed & 0x0F) : ((packed >> 4) & 0x0F));
            }
            ptr += packedBytes;
            if (packedBytes & 1) {
                if (ptr >= end) return false;
                ++ptr;
            }
        }
    }

    return true;
}

} // namespace

// Shared with GDI32's CreateDIBitmap (packed DIBs an app loads itself).
// Output is one palette index per pixel, top-down.
bool FlDecodeRleBitmapIndices(const uint8_t* src, size_t srcSize, int width, int height,
                              uint32_t compression, std::vector<uint8_t>& out) {
    return DecodeRleBitmapIndices(src, srcSize, width, height, compression, out);
}

void* CreateBitmapFromDIBPtr(const uint8_t* bmpData, uint32_t size, bool createDIBSection) {
    if (!bmpData) return nullptr;
    if (size != 0xFFFFFFFF && size < 12) return nullptr;

    uint32_t headerSize = *(uint32_t*)(bmpData);
    bool coreHeader = (headerSize == 12); // BITMAPCOREHEADER
    int32_t width = 0;
    int32_t height = 0;
    uint16_t bpp = 0;
    uint32_t compression = 0;
    uint32_t colorsUsed = 0;

    if (coreHeader) {
        width = *(const uint16_t*)(bmpData + 4);
        height = *(const uint16_t*)(bmpData + 6);
        bpp = *(const uint16_t*)(bmpData + 10);
        // COREHEADER bitmaps are implicitly BI_RGB and do not carry biClrUsed.
        compression = 0;
        colorsUsed = 0;
    } else {
        width = *(const int32_t*)(bmpData + 4);
        height = *(const int32_t*)(bmpData + 8);
        bpp = *(const uint16_t*)(bmpData + 14);
        compression = *(const uint32_t*)(bmpData + 16);
        colorsUsed = *(const uint32_t*)(bmpData + 32);
    }

    bool topDown = (height < 0);
    if (topDown) height = -height;

    LOG_INFO << "[User32] LoadBitmapA: " << width << "x" << height << " bpp=" << bpp
             << " compression=" << compression << " colorsUsed=" << colorsUsed
             << " coreHeader=" << coreHeader << std::endl;

    if (width <= 0 || height <= 0) {
        LOG_INFO << "[User32] LoadBitmapA: invalid dimensions" << std::endl;
        return nullptr;
    }

    if (size != 0xFFFFFFFF && headerSize > size) {
        LOG_INFO << "[User32] LoadBitmapA: invalid header size" << std::endl;
        return nullptr;
    }

    // Calculate color table size
    uint32_t colorTableSize = 0;
    if (bpp <= 8) {
        uint32_t entryCount = colorsUsed ? colorsUsed : (1u << bpp);
        colorTableSize = entryCount * (coreHeader ? 3u : 4u);
    }

    if (size != 0xFFFFFFFF && (uint64_t)headerSize + (uint64_t)colorTableSize > size) {
        LOG_INFO << "[User32] LoadBitmapA: truncated color table" << std::endl;
        return nullptr;
    }

    // Pixel data follows header, optional BI_BITFIELDS masks (for headerSize==40), and color table.
    uint32_t bitfieldsSize = (!coreHeader && compression == 3 && headerSize == 40) ? 12u : 0u;
    if (size != 0xFFFFFFFF && (uint64_t)headerSize + (uint64_t)bitfieldsSize + (uint64_t)colorTableSize > size) {
        LOG_INFO << "[User32] LoadBitmapA: truncated header/masks" << std::endl;
        return nullptr;
    }
    const uint8_t* pixelData = bmpData + headerSize + bitfieldsSize + colorTableSize;
    size_t pixelDataSize = (size == 0xFFFFFFFF || size < headerSize + bitfieldsSize + colorTableSize)
        ? 0
        : (size_t)(size - headerSize - bitfieldsSize - colorTableSize);

    // Calculate source pitch (rows are DWORD aligned)
    int srcPitch = ((width * bpp + 31) / 32) * 4;

    Gdi32::GdiBitmap bmp;
    bmp.width = width;
    bmp.height = height;

    // Store color table for paletted bitmaps
    if (bpp <= 8 && colorTableSize > 0) {
        int numColors = (int)(colorsUsed ? colorsUsed : (1u << bpp));
        int tableCap = createDIBSection ? (1 << bpp) : numColors;
        bmp.colorTable.assign((size_t)tableCap, 0);
        int copyColors = std::min(numColors, tableCap);
        for (int i = 0; i < copyColors; i++) {
            if (coreHeader) {
                const uint8_t* entry = bmpData + headerSize + (i * 3);
                uint8_t b = entry[0];
                uint8_t g = entry[1];
                uint8_t r = entry[2];
                bmp.colorTable[i] = (r << 16) | (g << 8) | b;
            } else {
                const uint32_t* colorTable = (const uint32_t*)(bmpData + headerSize + bitfieldsSize);
                bmp.colorTable[i] = colorTable[i] & (createDIBSection ? 0x00FFFFFFu : 0xFFFFFFFFu);
            }
        }
    }

    std::vector<uint8_t> decodedIndices;
    if (!coreHeader && (compression == FL_BI_RLE8 || compression == FL_BI_RLE4)) {
        if (topDown) {
            LOG_INFO << "[User32] LoadBitmapA: top-down compressed DIB unsupported by spec" << std::endl;
            return nullptr;
        }
        if ((compression == FL_BI_RLE8 && bpp != 8) || (compression == FL_BI_RLE4 && bpp != 4)) {
            LOG_INFO << "[User32] LoadBitmapA: invalid RLE format for bpp" << std::endl;
            return nullptr;
        }
        if (size == 0xFFFFFFFF || pixelDataSize == 0) {
            LOG_INFO << "[User32] LoadBitmapA: missing resource size for RLE bitmap" << std::endl;
            return nullptr;
        }
        if (!DecodeRleBitmapIndices(pixelData, pixelDataSize, width, height, compression, decodedIndices)) {
            LOG_INFO << "[User32] LoadBitmapA: RLE decode failed" << std::endl;
            return nullptr;
        }
        LOG_INFO << "[User32] LoadBitmapA: decoded compressed bitmap via RLE path" << std::endl;
    } else if (compression != FL_BI_RGB && !(createDIBSection && !coreHeader && compression == 3)) {
        LOG_INFO << "[User32] LoadBitmapA: unsupported bitmap compression " << compression << std::endl;
        return nullptr;
    }

    if (createDIBSection) {
        const uint64_t pitch = ((uint64_t)width * bpp + 31) / 32 * 4;
        const uint64_t size64 = pitch * (uint64_t)height;
        if (size64 > 0x7fffffffull) { guest::set_last_error(8); return nullptr; }
        uint32_t bitsAddr = (uint32_t)(uintptr_t)VirtualAlloc(nullptr, size64 ? (uint32_t)size64 : 1, 0x3000, 0x04);
        if (!bitsAddr) { guest::set_last_error(8); return nullptr; }
        uint8_t* dstBits = guest::ptr(bitsAddr);
        if (!dstBits) {
            VirtualFree((void*)(uintptr_t)bitsAddr, 0, 0x8000);
            return nullptr;
        }

        uint32_t handle = Gdi32::AllocBitmapHandle();
        bmp.handle = handle;
        bmp.bpp = bpp;
        bmp.topDown = topDown;
        bmp.guestBitsAddr = bitsAddr;
        bmp.guestBitsVirtualAlloc = true;
        bmp.biCompression = (compression == FL_BI_RLE8 || compression == FL_BI_RLE4) ? FL_BI_RGB : compression;
        if (compression == 3) {
            const uint8_t* m = bmpData + (headerSize >= 52 ? 40 : headerSize);
            bmp.rMask = *(const uint32_t*)(m + 0);
            bmp.gMask = *(const uint32_t*)(m + 4);
            bmp.bMask = *(const uint32_t*)(m + 8);
        }

        if (!decodedIndices.empty()) {
            // RLE decoded top-down; pack into bottom-up DIBSection guest bits.
            memset(dstBits, 0, (size_t)size64);
            for (int y = 0; y < height; ++y) {
                const uint8_t* srcRow = decodedIndices.data() + (size_t)y * (size_t)width;
                uint8_t* dstRow = dstBits + (size_t)(height - 1 - y) * (size_t)pitch;
                if (bpp == 8) {
                    memcpy(dstRow, srcRow, (size_t)width);
                } else if (bpp == 4) {
                    for (int x = 0; x < width; ++x) {
                        uint8_t idx = srcRow[x] & 0x0F;
                        if (x % 2 == 0) dstRow[x / 2] = (uint8_t)(idx << 4);
                        else dstRow[x / 2] |= idx;
                    }
                }
            }
        } else {
            size_t copyBytes = (pixelDataSize > 0) ? std::min<size_t>((size_t)size64, pixelDataSize) : (size_t)size64;
            memcpy(dstBits, pixelData, copyBytes);
        }

        Gdi32::s_bitmaps[handle] = std::move(bmp);
        LOG_INFO << "[User32] LoadImage: Created DIBSection handle=0x" << std::hex << handle
                 << " bits=0x" << bitsAddr << std::dec << " (" << width << "x" << height << "x" << bpp << ")" << std::endl;
        return (void*)(uintptr_t)handle;
    }

    // Create Gdi32::GdiBitmap (DDB)
    uint32_t handle = Gdi32::AllocBitmapHandle();
    bmp.handle = handle;
    bmp.bpp = 32; // Store as 32bpp RGBA internally
    bmp.topDown = true; // host-side buffer is always stored top-down
    bmp.pixels.resize(width * height * 4);

    // 24/32 bpp BI_RGB: whole rows without the per-pixel format switch below.
    if (decodedIndices.empty() && (bpp == 24 || bpp == 32) &&
        (pixelDataSize == 0 || pixelDataSize >= (size_t)srcPitch * height)) {
        for (int y = 0; y < height; y++) {
            const uint8_t* srcRow = pixelData + (size_t)(topDown ? y : height - 1 - y) * srcPitch;
            uint8_t* dstRow = bmp.pixels.data() + (size_t)y * width * 4;
            if (bpp == 32) {
                memcpy(dstRow, srcRow, (size_t)width * 4);
                continue;
            }
            for (int x = 0; x < width; x++, srcRow += 3, dstRow += 4) {
                dstRow[0] = srcRow[0];
                dstRow[1] = srcRow[1];
                dstRow[2] = srcRow[2];
                dstRow[3] = 255;
            }
        }
        Gdi32::s_bitmaps[handle] = std::move(bmp);
        LOG_INFO << "[User32] LoadBitmapA: Created bitmap handle=0x" << std::hex << handle << std::dec << std::endl;
        return (void*)(uintptr_t)handle;
    }

    // 8 bpp BI_RGB: direct palette lookup without per-pixel format branching.
    if (decodedIndices.empty() && bpp == 8 &&
        (pixelDataSize == 0 || pixelDataSize >= (size_t)srcPitch * height)) {
        const uint32_t* pal = bmp.colorTable.data();
        const size_t palSize = bmp.colorTable.size();
        for (int y = 0; y < height; y++) {
            const uint8_t* srcRow = pixelData + (size_t)(topDown ? y : height - 1 - y) * srcPitch;
            uint32_t* dstRow = reinterpret_cast<uint32_t*>(bmp.pixels.data() + (size_t)y * width * 4);
            for (int x = 0; x < width; x++) {
                const uint8_t idx = srcRow[x];
                dstRow[x] = (idx < palSize) ? (0xFF000000u | (pal[idx] & 0x00FFFFFFu))
                                            : (0xFF000000u | ((uint32_t)idx << 16) | ((uint32_t)idx << 8) | idx);
            }
        }
        Gdi32::s_bitmaps[handle] = std::move(bmp);
        LOG_INFO << "[User32] LoadBitmapA: Created bitmap handle=0x" << std::hex << handle << std::dec << std::endl;
        return (void*)(uintptr_t)handle;
    }

    // Convert pixels to 32bpp RGBA
    for (int y = 0; y < height; y++) {
        int srcY = topDown ? y : (height - 1 - y);
        const uint8_t* srcRow = decodedIndices.empty() ? (pixelData + srcY * srcPitch) : nullptr;
        uint8_t* dstRow = bmp.pixels.data() + y * width * 4;

        for (int x = 0; x < width; x++) {
            uint8_t r = 0, g = 0, b = 0, a = 255;

            if (bpp == 24) {
                b = srcRow[x * 3 + 0];
                g = srcRow[x * 3 + 1];
                r = srcRow[x * 3 + 2];
            } else if (bpp == 32) {
                b = srcRow[x * 4 + 0];
                g = srcRow[x * 4 + 1];
                r = srcRow[x * 4 + 2];
                a = srcRow[x * 4 + 3];
            } else if (bpp == 8) {
                uint8_t idx = decodedIndices.empty() ? srcRow[x] : decodedIndices[(size_t)y * (size_t)width + (size_t)x];
                if (idx < bmp.colorTable.size()) {
                    uint32_t color = bmp.colorTable[idx];
                    b = color & 0xFF;
                    g = (color >> 8) & 0xFF;
                    r = (color >> 16) & 0xFF;
                } else {
                    r = g = b = idx; // Fallback grayscale
                }
            } else if (bpp == 4) {
                uint8_t idx = 0;
                if (decodedIndices.empty()) {
                    uint8_t byteVal = srcRow[x / 2];
                    idx = (x % 2 == 0) ? (byteVal >> 4) : (byteVal & 0x0F);
                } else {
                    idx = decodedIndices[(size_t)y * (size_t)width + (size_t)x];
                }
                if (idx < bmp.colorTable.size()) {
                    uint32_t color = bmp.colorTable[idx];
                    b = color & 0xFF;
                    g = (color >> 8) & 0xFF;
                    r = (color >> 16) & 0xFF;
                }
            } else if (bpp == 1) {
                uint8_t byteVal = srcRow[x / 8];
                uint8_t bit = (byteVal >> (7 - (x % 8))) & 1;
                if (bit < bmp.colorTable.size()) {
                    uint32_t color = bmp.colorTable[bit];
                    b = color & 0xFF;
                    g = (color >> 8) & 0xFF;
                    r = (color >> 16) & 0xFF;
                } else {
                    r = g = b = bit ? 255 : 0;
                }
            }

            // Store as BGRA to match SDL_PIXELFORMAT_BGRA32
            dstRow[x * 4 + 0] = b;
            dstRow[x * 4 + 1] = g;
            dstRow[x * 4 + 2] = r;
            dstRow[x * 4 + 3] = a;
        }
    }

    Gdi32::s_bitmaps[handle] = std::move(bmp);
    LOG_INFO << "[User32] LoadBitmapA: Created bitmap handle=0x" << std::hex << handle << std::dec << std::endl;
    return (void*)(uintptr_t)handle;
}
} // namespace User32
