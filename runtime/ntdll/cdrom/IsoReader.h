#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <stdint.h>
#include <map>

struct IsoDirectoryRecord {
    uint8_t length;
    uint8_t ext_attr_length;
    uint32_t extent_location;
    uint32_t data_length;
    uint8_t datetime[7];
    uint8_t flags;
    uint8_t file_unit_size;
    uint8_t interleave_gap_size;
    uint16_t volume_seq_num;
    uint8_t name_length;
    std::string name;
    bool isDirectory;
};

class IsoReader {
public:
    IsoReader();
    ~IsoReader();

    bool Open(const std::string& hostPath);
    void Close();
    void Swap(IsoReader& other);
    bool IsOpen() const { return m_file.is_open(); }

    struct Entry {
        std::string name;
        uint32_t extent;
        uint32_t size;
        bool isDirectory;
    };

    bool GetEntry(const std::string& guestPath, Entry& outEntry);
    std::vector<Entry> ListDirectory(const std::string& guestPath);
    
    size_t Read(uint32_t extent, uint32_t offset, void* buffer, size_t size);
    std::string GetVolumeLabel() const { return m_volumeLabel; }

private:
    std::ifstream m_file;
    uint32_t m_rootExtent;
    uint32_t m_rootSize;
    std::string m_volumeLabel;
    bool m_isJoliet = false;

    bool ParseDirectory(uint32_t extent, uint32_t size, std::vector<Entry>& entries);
    std::string NormalizePath(const std::string& path);
    size_t ReadLogicalBytes(uint64_t logicalByteOffset, void* buffer, size_t size);
    bool ResolveCueDataTrack(const std::string& cuePath, std::string& outDataFile,
                             uint32_t& outSectorSize, uint32_t& outDataOffset,
                             uint64_t& outTrackStartByte);
    uint32_t m_rawSectorSize = 2048;
    uint32_t m_dataOffsetInSector = 0;
    uint64_t m_trackStartByte = 0;
};
