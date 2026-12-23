#include "shapeword/io/zip.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <stdexcept>

#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"

namespace shapeword::io {
namespace {

[[noreturn]] void bad(const std::string& what) {
    throw std::invalid_argument(what);
}

const std::array<std::uint32_t, 256>& crc_table() {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

void put16(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v));
    out.push_back(static_cast<std::uint8_t>(v >> 8));
}

void put32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    put16(out, v & 0xffffu);
    put16(out, v >> 16);
}

// Names are matched as 3MF asks (OPC part names): without case and without a leading '/'.
std::string key_of(const std::string& name) {
    std::string k = name;
    std::replace(k.begin(), k.end(), '\\', '/');
    while (!k.empty() && k.front() == '/') k.erase(k.begin());
    for (char& c : k) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return k;
}

constexpr std::uint32_t kLocal = 0x04034b50u, kCentral = 0x02014b50u, kEnd = 0x06054b50u;
constexpr std::uint16_t kDosDate = (0u << 9) | (1u << 5) | 1u;  // 1980-01-01, as reproducible zips use

}  // namespace

std::uint32_t crc32(const std::uint8_t* data, std::size_t size, std::uint32_t crc) {
    const auto& table = crc_table();
    crc = ~crc;
    for (std::size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xffu] ^ (crc >> 8);
    return ~crc;
}

// ---------------------------------------------------------------- writing
void ZipWriter::add(const std::string& name, const std::string& text, bool compress) {
    add(name, std::vector<std::uint8_t>(text.begin(), text.end()), compress);
}

void ZipWriter::add(const std::string& name, const std::vector<std::uint8_t>& bytes, bool compress) {
    Entry e;
    e.name = name;
    e.crc = crc32(bytes.data(), bytes.size());
    e.size = bytes.size();
    e.offset = out_.size();
    std::vector<std::uint8_t> packed;
    const std::vector<std::uint8_t>* body = &bytes;
    if (compress && !bytes.empty()) {
        packed = deflate_raw(bytes.data(), bytes.size());
        if (packed.size() < bytes.size()) {
            body = &packed;
            e.method = 8;
        }
    }
    e.compressed = body->size();
    if (e.offset + 30 + name.size() + e.compressed > 0xffffffffu) bad("the file would be larger than 4 GB");
    put32(out_, kLocal);
    put16(out_, 20);      // version needed: 2.0
    put16(out_, 0x0800);  // names are UTF-8
    put16(out_, e.method);
    put16(out_, 0);  // time
    put16(out_, kDosDate);
    put32(out_, e.crc);
    put32(out_, static_cast<std::uint32_t>(e.compressed));
    put32(out_, static_cast<std::uint32_t>(e.size));
    put16(out_, static_cast<std::uint32_t>(name.size()));
    put16(out_, 0);  // extra field
    out_.insert(out_.end(), name.begin(), name.end());
    out_.insert(out_.end(), body->begin(), body->end());
    entries_.push_back(std::move(e));
}

std::vector<std::uint8_t> ZipWriter::finish() {
    const std::uint64_t start = out_.size();
    for (const Entry& e : entries_) {
        put32(out_, kCentral);
        put16(out_, 20);  // made by: 2.0
        put16(out_, 20);
        put16(out_, 0x0800);
        put16(out_, e.method);
        put16(out_, 0);
        put16(out_, kDosDate);
        put32(out_, e.crc);
        put32(out_, static_cast<std::uint32_t>(e.compressed));
        put32(out_, static_cast<std::uint32_t>(e.size));
        put16(out_, static_cast<std::uint32_t>(e.name.size()));
        put16(out_, 0);  // extra
        put16(out_, 0);  // comment
        put16(out_, 0);  // disk
        put16(out_, 0);  // internal attributes
        put32(out_, 0);  // external attributes
        put32(out_, static_cast<std::uint32_t>(e.offset));
        out_.insert(out_.end(), e.name.begin(), e.name.end());
    }
    const std::uint64_t size = out_.size() - start;
    if (out_.size() > 0xffffffffu || entries_.size() > 0xffffu) bad("the file would be larger than 4 GB");
    put32(out_, kEnd);
    put16(out_, 0);
    put16(out_, 0);
    put16(out_, static_cast<std::uint32_t>(entries_.size()));
    put16(out_, static_cast<std::uint32_t>(entries_.size()));
    put32(out_, static_cast<std::uint32_t>(size));
    put32(out_, static_cast<std::uint32_t>(start));
    put16(out_, 0);
    entries_.clear();
    return std::move(out_);
}

// ---------------------------------------------------------------- reading
namespace {

struct Cursor {
    const std::vector<std::uint8_t>& f;
    std::uint64_t at;
    void need(std::uint64_t n) const {
        if (at > f.size() || n > f.size() - at) bad("this zip file is cut short or damaged");
    }
    std::uint32_t u16() {
        need(2);
        const std::uint32_t v = f[at] | (static_cast<std::uint32_t>(f[at + 1]) << 8);
        at += 2;
        return v;
    }
    std::uint32_t u32() {
        const std::uint32_t lo = u16();
        return lo | (u16() << 16);
    }
    std::uint64_t u64() {
        const std::uint64_t lo = u32();
        return lo | (static_cast<std::uint64_t>(u32()) << 32);
    }
};

constexpr std::uint32_t kEnd64 = 0x06064b50u, kLocator64 = 0x07064b50u;

}  // namespace

ZipReader::ZipReader(const std::vector<std::uint8_t>& file, std::size_t max_entries) : file_(file) {
    if (file.size() < 22) bad("this is not a zip file (too short)");
    // The end record is the last 22 bytes plus a comment of up to 65535 bytes.
    std::uint64_t end = UINT64_MAX;
    const std::uint64_t lowest = file.size() > 22 + 65535 ? file.size() - 22 - 65535 : 0;
    for (std::uint64_t at = file.size() - 22 + 1; at-- > lowest;) {
        if (file[at] == 0x50 && file[at + 1] == 0x4b && file[at + 2] == 0x05 && file[at + 3] == 0x06) {
            end = at;
            break;
        }
    }
    if (end == UINT64_MAX) bad("this is not a zip file (no end record)");
    Cursor c{file, end + 4};
    std::uint32_t disk = c.u16(), start_disk = c.u16();
    c.u16();
    std::uint64_t count = c.u16();
    std::uint64_t size = c.u32(), offset = c.u32();
    // Zip64 (lib3mf writes it always): a locator just before the end record points to a larger one.
    std::uint64_t directory_end = end;
    if (end >= 20) {
        Cursor l{file, end - 20};
        if (l.u32() == kLocator64) {
            l.u32();
            const std::uint64_t at = l.u64();
            if (at >= end - 20) bad("this zip file is damaged (its zip64 record is out of place)");
            Cursor z{file, at};
            if (z.u32() != kEnd64) bad("this zip file is damaged (its zip64 record is missing)");
            z.u64();
            z.u16();
            z.u16();
            disk = z.u32();
            start_disk = z.u32();
            z.u64();
            count = z.u64();
            size = z.u64();
            offset = z.u64();
            directory_end = at;
        }
    }
    if (disk != 0 || start_disk != 0) bad("zip files split over several disks are not supported");
    if (count > max_entries) bad("the zip file holds more than " + std::to_string(max_entries) + " files");
    if (offset > directory_end || size > directory_end - offset) bad("this zip file is damaged (its directory is out of place)");
    c.at = offset;
    for (std::uint64_t i = 0; i < count; ++i) {
        if (c.u32() != kCentral) bad("this zip file is damaged (a directory entry is missing)");
        c.u16();
        c.u16();
        const std::uint32_t flags = c.u16();
        Entry e;
        e.method = static_cast<std::uint16_t>(c.u16());
        c.u32();  // time and date
        e.crc = c.u32();
        e.compressed = c.u32();
        e.size = c.u32();
        const std::uint32_t name_length = c.u16(), extra = c.u16(), comment = c.u16();
        c.u16();
        c.u16();
        c.u32();
        std::uint64_t local = c.u32();
        c.need(name_length);
        e.name.assign(reinterpret_cast<const char*>(file.data() + c.at), name_length);
        c.at += name_length;
        // Zip64: sizes and offset that do not fit 32 bits are in an extra field, in this order.
        c.need(extra);
        const std::uint64_t extra_end = c.at + extra;
        bool zip64 = false;
        while (c.at + 4 <= extra_end) {
            const std::uint32_t id = c.u16(), length = c.u16();
            const std::uint64_t next = c.at + length;
            if (next > extra_end) bad("this zip file is damaged (an extra field runs past its entry)");
            if (id == 1) {
                zip64 = true;
                const auto take = [&](std::uint64_t& value) {
                    if (value != 0xffffffffu) return;
                    if (c.at + 8 > next) bad("this zip file is damaged (a zip64 field is too short)");
                    value = c.u64();
                };
                take(e.size);
                take(e.compressed);
                take(local);
            }
            c.at = next;
        }
        c.at = extra_end + comment;
        if (flags & 1u) bad("'" + e.name + "' in the zip file is encrypted");
        if (!zip64 && (e.compressed == 0xffffffffu || e.size == 0xffffffffu || local == 0xffffffffu)) {
            bad("this zip file is damaged (a size is missing its zip64 field)");
        }
        if (!e.name.empty() && e.name.back() == '/') continue;  // a folder
        Cursor l{file, local};
        if (l.u32() != kLocal) bad("this zip file is damaged ('" + e.name + "' is not where its directory says)");
        l.at += 22;
        const std::uint32_t local_name = l.u16(), local_extra = l.u16();
        e.data = l.at + local_name + local_extra;
        l.at = e.data;
        l.need(e.compressed);
        e.key = key_of(e.name);
        entries_.push_back(std::move(e));
    }
}

const ZipReader::Entry* ZipReader::find(const std::string& name) const {
    const std::string k = key_of(name);
    for (const Entry& e : entries_) {
        if (e.key == k) return &e;
    }
    return nullptr;
}

bool ZipReader::contains(const std::string& name) const {
    return find(name) != nullptr;
}

std::vector<std::string> ZipReader::names() const {
    std::vector<std::string> out;
    for (const Entry& e : entries_) out.push_back(e.name);
    return out;
}

std::vector<std::uint8_t> ZipReader::read(const std::string& name, std::size_t max_bytes) const {
    const Entry* e = find(name);
    if (!e) bad("the zip file has no '" + name + "'");
    if (e->size > max_bytes) bad("'" + e->name + "' is larger than " + std::to_string(max_bytes >> 20) + " MB");
    std::vector<std::uint8_t> out;
    const std::uint8_t* data = file_.data() + e->data;
    if (e->method == 0) {
        if (e->compressed != e->size) bad("'" + e->name + "' in the zip file is damaged");
        out.assign(data, data + e->size);
    } else if (e->method == 8) {
        try {
            out = inflate_raw(data, static_cast<std::size_t>(e->compressed), static_cast<std::size_t>(e->size));
        } catch (const std::invalid_argument&) {
            bad("'" + e->name + "' in the zip file is damaged");
        }
    } else {
        bad("'" + e->name + "' is compressed in a way Shapeword cannot read (method " + std::to_string(e->method) + ")");
    }
    if (crc32(out.data(), out.size()) != e->crc) bad("'" + e->name + "' in the zip file is damaged (its checksum does not match)");
    return out;
}

}  // namespace shapeword::io
