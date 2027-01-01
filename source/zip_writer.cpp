#ifdef ENABLE_DOWNLOAD
#include "zip_writer.hpp"
#include <array>
#include <limits>

namespace {

constexpr uint32_t localSignature = 0x04034b50;
constexpr uint32_t centralSignature = 0x02014b50;
constexpr uint32_t endSignature = 0x06054b50;
constexpr uint16_t versionNeeded = 20;
constexpr uint16_t utf8Flag = 1u << 11;
constexpr uint16_t dosDate = (0u << 9) | (1u << 5) | 1u;

const std::array<uint32_t, 256> &crcTable() {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    return table;
}

uint32_t crcUpdate(uint32_t crc, const uint8_t *data, size_t size) {
    const auto &table = crcTable();
    crc = ~crc;
    for (size_t i = 0; i < size; i++)
        crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

void put16(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v));
    out.push_back(static_cast<uint8_t>(v >> 8));
}

void put32(std::vector<uint8_t> &out, uint32_t v) {
    put16(out, static_cast<uint16_t>(v));
    put16(out, static_cast<uint16_t>(v >> 16));
}

} // namespace

ZipWriter::~ZipWriter() { abort(); }

void ZipWriter::abort() {
    if (file) std::fclose(file);
    file = nullptr;
    inEntry = false;
    entries.clear();
}

bool ZipWriter::open(const std::string &path) {
    abort();
    failed = false;
    written = 0;
    file = std::fopen(path.c_str(), "wb");
    return file != nullptr;
}

bool ZipWriter::writeBytes(const void *data, size_t size) {
    if (!file || failed) return false;
    if (size && std::fwrite(data, 1, size, file) != size) {
        failed = true;
        return false;
    }
    written += size;
    return true;
}

uint32_t ZipWriter::position() const { return static_cast<uint32_t>(written); }

bool ZipWriter::beginEntry(const std::string &name) {
    if (!file || failed || inEntry || name.empty() || name.size() > 0xFFFF) return false;
    if (entries.size() >= 0xFFFF || written > std::numeric_limits<uint32_t>::max() - 0x10000) return false;

    current = Entry{};
    current.name = name;
    current.offset = position();

    std::vector<uint8_t> header;
    put32(header, localSignature);
    put16(header, versionNeeded);
    put16(header, utf8Flag);
    put16(header, 0);
    put16(header, 0);
    put16(header, dosDate);
    put32(header, 0);
    put32(header, 0);
    put32(header, 0);
    put16(header, static_cast<uint16_t>(name.size()));
    put16(header, 0);
    header.insert(header.end(), name.begin(), name.end());
    if (!writeBytes(header.data(), header.size())) return false;
    inEntry = true;
    return true;
}

bool ZipWriter::write(const void *data, size_t size) {
    if (!inEntry || failed) return false;
    if (size > std::numeric_limits<uint32_t>::max() - current.size) {
        failed = true;
        return false;
    }
    current.crc = crcUpdate(current.crc, static_cast<const uint8_t *>(data), size);
    current.size += static_cast<uint32_t>(size);
    return writeBytes(data, size);
}

bool ZipWriter::endEntry() {
    if (!inEntry || failed) return false;
    inEntry = false;

    const long end = std::ftell(file);
    std::vector<uint8_t> fields;
    put32(fields, current.crc);
    put32(fields, current.size);
    put32(fields, current.size);
    if (end < 0 || std::fseek(file, static_cast<long>(current.offset) + 14, SEEK_SET) != 0 ||
        std::fwrite(fields.data(), 1, fields.size(), file) != fields.size() ||
        std::fseek(file, end, SEEK_SET) != 0) {
        failed = true;
        return false;
    }
    entries.push_back(current);
    return true;
}

bool ZipWriter::addEntry(const std::string &name, const void *data, size_t size) {
    return beginEntry(name) && write(data, size) && endEntry();
}

bool ZipWriter::finish() {
    if (!file || failed || inEntry) return false;

    const uint32_t directoryStart = position();
    std::vector<uint8_t> directory;
    for (const Entry &entry : entries) {
        put32(directory, centralSignature);
        put16(directory, versionNeeded);
        put16(directory, versionNeeded);
        put16(directory, utf8Flag);
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, dosDate);
        put32(directory, entry.crc);
        put32(directory, entry.size);
        put32(directory, entry.size);
        put16(directory, static_cast<uint16_t>(entry.name.size()));
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, 0);
        put16(directory, 0);
        put32(directory, 0);
        put32(directory, entry.offset);
        directory.insert(directory.end(), entry.name.begin(), entry.name.end());
    }
    const uint32_t directorySize = static_cast<uint32_t>(directory.size());

    put32(directory, endSignature);
    put16(directory, 0);
    put16(directory, 0);
    put16(directory, static_cast<uint16_t>(entries.size()));
    put16(directory, static_cast<uint16_t>(entries.size()));
    put32(directory, directorySize);
    put32(directory, directoryStart);
    put16(directory, 0);

    const bool ok = writeBytes(directory.data(), directory.size());
    const bool closed = std::fclose(file) == 0;
    file = nullptr;
    entries.clear();
    return ok && closed;
}
#endif
