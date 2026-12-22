#include "IsoReader.h"
#include <iostream>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <regex>

#define SECTOR_SIZE 2048

#pragma pack(push, 1)
struct RawDirectoryRecord {
    uint8_t length;
    uint8_t ext_attr_length;
    uint32_t extent_le;
    uint32_t extent_be;
    uint32_t size_le;
    uint32_t size_be;
    uint8_t datetime[7];
    uint8_t flags;
    uint8_t file_unit_size;
    uint8_t interleave_gap_size;
    uint16_t volume_seq_le;
    uint16_t volume_seq_be;
    uint8_t name_length;
    char name[1];
};
#pragma pack(pop)

IsoReader::IsoReader() : m_rootExtent(0), m_rootSize(0) {}

IsoReader::~IsoReader() {
    Close();
}

bool IsoReader::ResolveCueDataTrack(const std::string& cuePath, std::string& outDataFile,
                                      uint32_t& outSectorSize, uint32_t& outDataOffset,
                                      uint64_t& outTrackStartByte) {
    std::ifstream in(cuePath);
    if (!in) return false;

    const std::filesystem::path cueDir = std::filesystem::path(cuePath).parent_path();
    static const std::regex fileRe(R"re(^\s*FILE\s+"?([^"]+?)"?\s+\w+\s*$)re", std::regex::icase);
    static const std::regex trackRe(R"(^\s*TRACK\s+(\d+)\s+(\S+)\s*$)", std::regex::icase);
    static const std::regex indexRe(R"(^\s*INDEX\s+(\d+)\s+(\d+):(\d+):(\d+)\s*$)", std::regex::icase);

    auto lowerStr = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };

    auto findFileInDir = [&](const std::string& name) -> std::string {
        std::filesystem::path direct = cueDir / std::filesystem::path(name).filename();
        std::error_code ec;
        if (std::filesystem::is_regular_file(direct, ec)) return direct.string();
        std::filesystem::path rel = cueDir / name;
        if (std::filesystem::is_regular_file(rel, ec)) return rel.string();
        const std::string target = lowerStr(std::filesystem::path(name).filename().string());
        for (const auto& entry : std::filesystem::directory_iterator(cueDir, ec)) {
            if (entry.is_regular_file(ec) && lowerStr(entry.path().filename().string()) == target) {
                return entry.path().string();
            }
        }
        return "";
    };

    std::string currentFile;
    bool inDataTrack = false;
    std::string line;
    std::smatch m;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (std::regex_match(line, m, fileRe)) {
            if (inDataTrack) break;
            currentFile = findFileInDir(m[1].str());
        } else if (std::regex_match(line, m, trackRe) && !currentFile.empty()) {
            if (inDataTrack) break;
            const std::string mode = lowerStr(m[2].str());
            if (mode == "audio") continue;
            if (mode == "mode1/2352") {
                outSectorSize = 2352;
                outDataOffset = 16;
            } else if (mode == "mode2/2352") {
                outSectorSize = 2352;
                outDataOffset = 24;
            } else if (mode == "mode2/2336") {
                outSectorSize = 2336;
                outDataOffset = 8;
            } else {
                outSectorSize = 2048;
                outDataOffset = 0;
            }
            outDataFile = currentFile;
            outTrackStartByte = 0;
            inDataTrack = true;
        } else if (std::regex_match(line, m, indexRe) && inDataTrack && std::stoi(m[1].str()) == 1) {
            const uint64_t lba = ((uint64_t)std::stoi(m[2].str()) * 60 + (uint64_t)std::stoi(m[3].str())) * 75 +
                                 (uint64_t)std::stoi(m[4].str());
            outTrackStartByte = lba * outSectorSize;
            break;
        }
    }
    return inDataTrack && !outDataFile.empty();
}

size_t IsoReader::ReadLogicalBytes(uint64_t logicalByteOffset, void* buffer, size_t size) {
    if (!m_file.is_open() || !buffer || size == 0) return 0;
    if (m_rawSectorSize == SECTOR_SIZE && m_dataOffsetInSector == 0 && m_trackStartByte == 0) {
        m_file.clear();
        m_file.seekg(static_cast<std::streamoff>(logicalByteOffset));
        m_file.read((char*)buffer, size);
        return (size_t)m_file.gcount();
    }

    uint8_t* dst = static_cast<uint8_t*>(buffer);
    size_t totalRead = 0;
    while (totalRead < size) {
        const uint64_t pos = logicalByteOffset + totalRead;
        const uint64_t sector = pos / SECTOR_SIZE;
        const size_t inSector = (size_t)(pos % SECTOR_SIZE);
        const size_t chunk = std::min(size - totalRead, (size_t)(SECTOR_SIZE - inSector));
        const uint64_t fileOffset = m_trackStartByte + sector * m_rawSectorSize + m_dataOffsetInSector + inSector;
        m_file.clear();
        m_file.seekg(static_cast<std::streamoff>(fileOffset));
        m_file.read((char*)(dst + totalRead), chunk);
        const size_t got = (size_t)m_file.gcount();
        totalRead += got;
        if (got < chunk) break;
    }
    return totalRead;
}

bool IsoReader::Open(const std::string& hostPath) {
    Close();
    m_rawSectorSize = SECTOR_SIZE;
    m_dataOffsetInSector = 0;
    m_trackStartByte = 0;

    std::string imagePath = hostPath;
    std::string ext = std::filesystem::path(hostPath).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    if (ext == ".cue") {
        if (!ResolveCueDataTrack(hostPath, imagePath, m_rawSectorSize, m_dataOffsetInSector, m_trackStartByte)) {
            return false;
        }
    }

    m_file.open(imagePath, std::ios::binary);
    if (!m_file.is_open()) return false;

    char buffer[SECTOR_SIZE];
    // Auto-detect raw 2352-byte sector .bin/.img images when opened directly without a .cue.
    if (ext != ".cue") {
        if (ReadLogicalBytes(16ULL * SECTOR_SIZE, buffer, SECTOR_SIZE) != SECTOR_SIZE ||
            buffer[0] != 0x01 || std::string(buffer + 1, 5) != "CD001") {
            m_rawSectorSize = 2352;
            m_dataOffsetInSector = 16;
            if (ReadLogicalBytes(16ULL * SECTOR_SIZE, buffer, SECTOR_SIZE) != SECTOR_SIZE ||
                buffer[0] != 0x01 || std::string(buffer + 1, 5) != "CD001") {
                m_dataOffsetInSector = 24;
            }
        }
    }

    // Seek to sector 16 (Primary Volume Descriptor)
    if (ReadLogicalBytes(16ULL * SECTOR_SIZE, buffer, SECTOR_SIZE) != SECTOR_SIZE ||
        buffer[0] != 0x01 || std::string(buffer + 1, 5) != "CD001") {
        Close();
        return false;
    }

    // Root directory record starts at offset 156 in PVD
    RawDirectoryRecord* root = (RawDirectoryRecord*)(buffer + 156);
    m_rootExtent = root->extent_le;
    m_rootSize = root->size_le;

    // Volume label at offset 40, 32 bytes
    m_volumeLabel = std::string(buffer + 40, 32);
    // Trim trailing spaces
    size_t last = m_volumeLabel.find_last_not_of(' ');
    if (last != std::string::npos) m_volumeLabel = m_volumeLabel.substr(0, last + 1);
    else m_volumeLabel = "";

    m_isJoliet = false;
    // Scan subsequent Volume Descriptors for a Joliet Supplementary Volume Descriptor
    for (int sec = 17; sec < 32; ++sec) {
        if (ReadLogicalBytes(static_cast<uint64_t>(sec) * SECTOR_SIZE, buffer, SECTOR_SIZE) != SECTOR_SIZE ||
            std::string(buffer + 1, 5) != "CD001") break;
        const uint8_t type = static_cast<uint8_t>(buffer[0]);
        if (type == 0xFF) break;
        if (type == 0x02 &&
            buffer[88] == '%' && buffer[89] == '/' &&
            (buffer[90] == '@' || buffer[90] == 'C' || buffer[90] == 'E')) {
            RawDirectoryRecord* jRoot = (RawDirectoryRecord*)(buffer + 156);
            m_rootExtent = jRoot->extent_le;
            m_rootSize = jRoot->size_le;
            m_isJoliet = true;
            break;
        }
    }

    return true;
}

void IsoReader::Close() {
    if (m_file.is_open()) m_file.close();
    m_isJoliet = false;
    m_rawSectorSize = SECTOR_SIZE;
    m_dataOffsetInSector = 0;
    m_trackStartByte = 0;
}

void IsoReader::Swap(IsoReader& other) {
    m_file.swap(other.m_file);
    std::swap(m_rootExtent, other.m_rootExtent);
    std::swap(m_rootSize, other.m_rootSize);
    m_volumeLabel.swap(other.m_volumeLabel);
    std::swap(m_isJoliet, other.m_isJoliet);
    std::swap(m_rawSectorSize, other.m_rawSectorSize);
    std::swap(m_dataOffsetInSector, other.m_dataOffsetInSector);
    std::swap(m_trackStartByte, other.m_trackStartByte);
}

std::string IsoReader::NormalizePath(const std::string& path) {
    std::string res = path;
    std::replace(res.begin(), res.end(), '/', '\\');
    res.erase(std::unique(res.begin(), res.end(), [](char a, char b) {
        return a == '\\' && b == '\\';
    }), res.end());
    if (!res.empty() && res[0] == '\\') res = res.substr(1);
    if (res.length() >= 2 && res[1] == ':') res = res.substr(2);
    if (!res.empty() && res[0] == '\\') res = res.substr(1);
    return res;
}

bool IsoReader::ParseDirectory(uint32_t extent, uint32_t size, std::vector<Entry>& entries) {
    std::vector<char> buffer(size);
    if (ReadLogicalBytes(static_cast<uint64_t>(extent) * SECTOR_SIZE, buffer.data(), size) == 0) {
        return false;
    }

    size_t offset = 0;
    while (offset < size) {
        RawDirectoryRecord* rec = (RawDirectoryRecord*)(buffer.data() + offset);
        if (rec->length == 0) {
            // Sector padding or end
            offset = (offset + SECTOR_SIZE) & ~(SECTOR_SIZE - 1);
            continue;
        }

        if (rec->name_length > 0) {
            std::string name;
            if (rec->name_length == 1 && rec->name[0] == 0) name = ".";
            else if (rec->name_length == 1 && rec->name[0] == 1) name = "..";
            else {
                if (m_isJoliet) {
                    const uint8_t* raw = reinterpret_cast<const uint8_t*>(rec->name);
                    for (uint8_t i = 0; i + 1 < rec->name_length; i += 2) {
                        uint16_t ch = (static_cast<uint16_t>(raw[i]) << 8) | raw[i + 1];
                        if (ch == 0) break;
                        if (ch < 0x80) {
                            name.push_back(static_cast<char>(ch));
                        } else if (ch < 0x800) {
                            name.push_back(static_cast<char>(0xC0 | (ch >> 6)));
                            name.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                        } else {
                            name.push_back(static_cast<char>(0xE0 | (ch >> 12)));
                            name.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
                            name.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
                        }
                    }
                } else {
                    name = std::string(rec->name, rec->name_length);
                }
                // Strip version suffix (;1)
                size_t semicolon = name.find(';');
                if (semicolon != std::string::npos) name = name.substr(0, semicolon);
                // ISO names may end with dot if no extension
                if (!name.empty() && name.back() == '.') name.pop_back();
            }

            // An associated file (flag bit 2) shares its name with the file it
            // belongs to; Mac/PC hybrid discs store each file's resource fork
            // this way, ahead of the data. Windows does not list them, and a
            // lookup by name must reach the data file.
            constexpr uint8_t kAssociatedFile = 0x04;
            if (name != "." && name != ".." && !(rec->flags & kAssociatedFile)) {
                Entry entry;
                entry.name = name;
                entry.extent = rec->extent_le;
                entry.size = rec->size_le;
                entry.isDirectory = (rec->flags & 2) != 0;
                entries.push_back(entry);
            }
        }

        offset += rec->length;
    }
    return true;
}

bool IsoReader::GetEntry(const std::string& guestPath, Entry& outEntry) {
    std::string path = NormalizePath(guestPath);
    if (path.empty()) {
        outEntry.name = "";
        outEntry.extent = m_rootExtent;
        outEntry.size = m_rootSize;
        outEntry.isDirectory = true;
        return true;
    }

    uint32_t currentExtent = m_rootExtent;
    uint32_t currentSize = m_rootSize;

    size_t start = 0;
    while (start < path.length()) {
        size_t end = path.find('\\', start);
        std::string part = path.substr(start, (end == std::string::npos) ? std::string::npos : end - start);
        
        std::vector<Entry> entries;
        ParseDirectory(currentExtent, currentSize, entries);

        bool found = false;
        for (auto& e : entries) {
            if (e.name.size() == part.size() && std::equal(e.name.begin(), e.name.end(), part.begin(),
                    [](unsigned char left, unsigned char right) {
                        return std::tolower(left) == std::tolower(right);
                    })) {
                currentExtent = e.extent;
                currentSize = e.size;
                outEntry = e;
                found = true;
                break;
            }
        }

        if (!found) return false;
        if (end == std::string::npos) break;
        start = end + 1;
        if (!outEntry.isDirectory) return false; // Found a file when we needed a directory
    }

    return true;
}

std::vector<IsoReader::Entry> IsoReader::ListDirectory(const std::string& guestPath) {
    Entry dirEntry;
    if (!GetEntry(guestPath, dirEntry) || !dirEntry.isDirectory) return {};

    std::vector<Entry> entries;
    ParseDirectory(dirEntry.extent, dirEntry.size, entries);
    return entries;
}

size_t IsoReader::Read(uint32_t extent, uint32_t offset, void* buffer, size_t size) {
    return ReadLogicalBytes(static_cast<uint64_t>(extent) * SECTOR_SIZE + offset, buffer, size);
}
