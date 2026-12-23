#pragma once

// Zip archives, as 3MF files are: a writer (deflate or stored) and a reader for untrusted files.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shapeword::io {

// CRC-32 as zip files use it (the one of PNG and gzip).
std::uint32_t crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc = 0);

class ZipWriter {
public:
    // Adds a file. `compress` deflates it (worth it for text); otherwise it is stored as it is.
    void add(const std::string& name, const std::vector<std::uint8_t>& bytes, bool compress = true);
    void add(const std::string& name, const std::string& text, bool compress = true);
    // The whole archive. Throws std::invalid_argument past the 4 GB of a zip without zip64.
    std::vector<std::uint8_t> finish();

private:
    struct Entry {
        std::string name;
        std::uint32_t crc = 0;
        std::uint64_t compressed = 0, size = 0, offset = 0;
        std::uint16_t method = 0;
    };
    std::vector<Entry> entries_;
    std::vector<std::uint8_t> out_;
};

// A zip archive read from memory (untrusted: every offset and size is checked), also zip64 as lib3mf
// writes it; split archives, encryption and methods other than stored and deflate are refused.
// Names are compared without case and without a leading '/', as 3MF's packaging rules ask.
class ZipReader {
public:
    // Throws std::invalid_argument if this is not a zip archive it can read.
    explicit ZipReader(const std::vector<std::uint8_t>& file, std::size_t max_entries = 10'000);
    bool contains(const std::string& name) const;
    // The file's bytes, at most `max_bytes` of them. Throws std::invalid_argument if it is missing,
    // larger, damaged or its checksum does not match.
    std::vector<std::uint8_t> read(const std::string& name, std::size_t max_bytes) const;
    std::vector<std::string> names() const;

private:
    struct Entry {
        std::string name, key;
        std::uint16_t method = 0;
        std::uint32_t crc = 0;
        std::uint64_t compressed = 0, size = 0, data = 0;
    };
    const Entry* find(const std::string& name) const;
    const std::vector<std::uint8_t>& file_;
    std::vector<Entry> entries_;
};

}  // namespace shapeword::io
