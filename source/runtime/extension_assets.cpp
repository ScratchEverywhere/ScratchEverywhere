#include <extension_assets.hpp>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>
#include <zip_archive.hpp>

namespace {

std::unordered_map<std::string, std::vector<uint8_t>> &assets() {
    static std::unordered_map<std::string, std::vector<uint8_t>> map;
    return map;
}

class OverlayZipArchive : public ZipArchive {
  public:
    explicit OverlayZipArchive(std::unique_ptr<ZipArchive> inner) : inner_(std::move(inner)) {}

    std::unique_ptr<ZipArchive> release() { return std::move(inner_); }

    bool openFile(const std::string &path) override { return inner_->openFile(path); }
    bool openMemory(const void *data, size_t size) override { return inner_->openMemory(data, size); }
    bool openStream(std::istream *stream, uint64_t size) override { return inner_->openStream(stream, size); }

    void *extractToHeap(const std::string &name, size_t *outSize) override {
        if (void *copy = ExtensionAssets::copyToHeap(name, outSize)) {
            owned_.insert(copy);
            return copy;
        }
        return inner_->extractToHeap(name, outSize);
    }

    void freeHeap(void *ptr) override {
        if (owned_.erase(ptr) != 0) free(ptr);
        else inner_->freeHeap(ptr);
    }

    bool extractAll(const std::function<std::string(const std::string &name)> &decide,
                    const std::function<bool(size_t done, size_t total)> &progress = nullptr) override { return inner_->extractAll(decide, progress); }

  private:
    std::unique_ptr<ZipArchive> inner_;
    std::unordered_set<void *> owned_;
};

OverlayZipArchive *installedOverlay = nullptr;

void unwrapArchive() {
    if (installedOverlay && Unzip::zipArchive.get() == installedOverlay) {
        std::unique_ptr<ZipArchive> inner = installedOverlay->release();
        Unzip::zipArchive = std::move(inner);
    }
    installedOverlay = nullptr;
}

} // namespace

void ExtensionAssets::add(const std::string &name, std::vector<uint8_t> bytes) {
    assets()[name] = std::move(bytes);
    if (Unzip::zipArchive && Unzip::zipArchive.get() != installedOverlay) {
        auto overlay = std::make_unique<OverlayZipArchive>(std::move(Unzip::zipArchive));
        installedOverlay = overlay.get();
        Unzip::zipArchive = std::move(overlay);
    }
}

const std::vector<uint8_t> *ExtensionAssets::find(const std::string &name) {
    if (assets().empty()) return nullptr;
    auto it = assets().find(name);
    return it == assets().end() ? nullptr : &it->second;
}

void *ExtensionAssets::copyToHeap(const std::string &name, size_t *outSize) {
    const std::vector<uint8_t> *bytes = find(name);
    if (!bytes || bytes->empty()) return nullptr;
    void *copy = malloc(bytes->size());
    if (!copy) return nullptr;
    memcpy(copy, bytes->data(), bytes->size());
    if (outSize) *outSize = bytes->size();
    return copy;
}

bool ExtensionAssets::empty() {
    return assets().empty();
}

void ExtensionAssets::forgetArchive() {
    installedOverlay = nullptr;
}

void ExtensionAssets::clear() {
    assets().clear();
    unwrapArchive();
}
