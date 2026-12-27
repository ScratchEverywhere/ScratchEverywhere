#include <cstdio>
#include <net/ca_bundle.hpp>
#include <os.hpp>
#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

std::vector<unsigned char> loadCaBundle() {
    const std::string path = OS::getRomFSLocation() + "gfx/certs/cacert.pem";
#ifdef USE_BUNDLE
    auto entry = Bundle::assets().find(path);
    if (!entry) return {};
    std::vector<unsigned char> buffer(entry->size() + 1);
    if (bundle_read_all(&entry->raw(), buffer.data(), entry->size()) < 0) return {};
#else
    FILE *file = fopen(path.c_str(), "rb");
    if (!file) return {};
    fseek(file, 0, SEEK_END);
    const long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    std::vector<unsigned char> buffer(size > 0 ? size + 1 : 0);
    const bool ok = size > 0 && fread(buffer.data(), 1, size, file) == (size_t)size;
    fclose(file);
    if (!ok) return {};
#endif
    buffer.back() = '\0';
    return buffer;
}
