#include "zip_archive.hpp"

#include <cstring>
#include <istream>
#include <log.hpp>
#include <miniz.h>

#if defined(__XBOX__)
#include <mutex>
static std::mutex s_minizArchiveMutex;
#endif

namespace {

class MinizZipArchive : public ZipArchive {
  public:
    ~MinizZipArchive() override {
        if (opened) mz_zip_reader_end(&archive);
    }

    bool openFile(const std::string &path) override {
        memset(&archive, 0, sizeof(archive));
        opened = mz_zip_reader_init_file(&archive, path.c_str(), 0);
        return opened;
    }

    bool openMemory(const void *data, size_t size) override {
        memset(&archive, 0, sizeof(archive));
        opened = mz_zip_reader_init_mem(&archive, data, size, 0);
        return opened;
    }

    bool openStream(std::istream *stream, uint64_t size) override {
        memset(&archive, 0, sizeof(archive));
        archive.m_pIO_opaque = stream;
        archive.m_pRead = &MinizZipArchive::streamReadFunc;
        opened = mz_zip_reader_init(&archive, size, 0);
        return opened;
    }

    void *extractToHeap(const std::string &name, size_t *outSize) override {
#if defined(__XBOX__)
        std::lock_guard<std::mutex> lock(s_minizArchiveMutex);
#endif
        if (!opened) return nullptr;
        int file_index = mz_zip_reader_locate_file(&archive, name.c_str(), nullptr, 0);
#if defined(__XBOX__)
        if (file_index < 0) {
            file_index = mz_zip_reader_locate_file(&archive, ("./" + name).c_str(), nullptr, 0);
        }
        if (file_index < 0) {
            mz_uint numFiles = mz_zip_reader_get_num_files(&archive);
            size_t name_len = name.size();
            for (mz_uint i = 0; i < numFiles; i++) {
                mz_zip_archive_file_stat st;
                if (mz_zip_reader_file_stat(&archive, i, &st)) {
                    size_t st_len = strlen(st.m_filename);
                    if (st_len == name_len && strcmp(st.m_filename, name.c_str()) == 0) {
                        file_index = static_cast<int>(i);
                        break;
                    } else if (st_len > name_len &&
                               st.m_filename[st_len - name_len - 1] == '/' &&
                               strcmp(st.m_filename + st_len - name_len, name.c_str()) == 0) {
                        file_index = static_cast<int>(i);
                        break;
                    }
                }
            }
        }
#endif
        if (file_index < 0) {
            Log::logWarning("Zip: entry not found: " + name);
            return nullptr;
        }
        void *data = mz_zip_reader_extract_to_heap(&archive, file_index, outSize, 0);
        if (!data) {
            std::string detail;
            mz_zip_archive_file_stat st;
            if (mz_zip_reader_file_stat(&archive, file_index, &st)) {
                detail = " (" + std::to_string(st.m_uncomp_size / 1024) + " KB)";
            }
            Log::logWarning("Zip: failed to extract " + name + detail + ": " +
                            mz_zip_get_error_string(mz_zip_get_last_error(&archive)));
        }
        return data;
    }

    void freeHeap(void *ptr) override {
        mz_free(ptr);
    }

    bool extractAll(const std::function<std::string(const std::string &)> &decide,
                    const std::function<bool(size_t, size_t)> &progress = nullptr) override {
        if (!opened) return false;
        mz_uint numFiles = mz_zip_reader_get_num_files(&archive);
        if (progress && !progress(0, numFiles)) return false;
        for (mz_uint i = 0; i < numFiles; i++) {
            if (progress && !progress(i, numFiles)) return false;
            mz_zip_archive_file_stat st;
            if (!mz_zip_reader_file_stat(&archive, i, &st)) continue;

            std::string outPath = decide(st.m_filename);
            if (outPath.empty()) continue;

            if (!mz_zip_reader_extract_to_file(&archive, i, outPath.c_str(), 0)) return false;
        }
        if (progress) progress(numFiles, numFiles);
        return true;
    }

  private:
    static size_t streamReadFunc(void *pOpaque, mz_uint64 file_ofs, void *pBuf, size_t n) {
        std::istream *stream = static_cast<std::istream *>(pOpaque);
        stream->clear();
        stream->seekg(file_ofs, std::ios::beg);
        stream->read(static_cast<char *>(pBuf), n);
        return static_cast<size_t>(stream->gcount());
    }

    mz_zip_archive archive{};
    bool opened = false;
};

} // namespace

std::unique_ptr<ZipArchive> createZipArchive() {
    return std::make_unique<MinizZipArchive>();
}
