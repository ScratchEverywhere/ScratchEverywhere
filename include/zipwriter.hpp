#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <se_export.hpp>
#include <string>
#include <vector>

class SE_EXPORT ZipWriter {
  public:
    ZipWriter() = default;
    ~ZipWriter();
    ZipWriter(const ZipWriter &) = delete;
    ZipWriter &operator=(const ZipWriter &) = delete;

    bool open(const std::string &path);
    bool beginEntry(const std::string &name);
    bool write(const void *data, size_t size);
    bool endEntry();
    bool addEntry(const std::string &name, const void *data, size_t size);
    bool finish();
    void abort();

  private:
    struct Entry {
        std::string name;
        uint32_t crc = 0;
        uint32_t size = 0;
        uint32_t offset = 0;
    };

    bool writeBytes(const void *data, size_t size);
    uint32_t position() const;

    FILE *file = nullptr;
    std::vector<Entry> entries;
    Entry current;
    bool inEntry = false;
    bool failed = false;
    uint64_t written = 0;
};
