#ifdef ENABLE_DOWNLOAD
#include "project_source.hpp"
#include "install_index.hpp"
#include "scratch_source.hpp"
#include "scratchbox_source.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem.hpp>
#include <memory>
#include <net/http.hpp>
#include <os.hpp>

const std::vector<ProjectSource *> &ProjectSources::all() {
    static const std::vector<ProjectSource *> sources = [] {
        static ScratchBoxSource scratchBox;
        static ScratchSource scratch;
        return std::vector<ProjectSource *>{&scratchBox, &scratch};
    }();
    return sources;
}

ProjectSource *ProjectSources::find(const std::string &id) {
    for (ProjectSource *source : all())
        if (source->id() == id) return source;
    return nullptr;
}

int ProjectSources::cardThumbWidth() {
#if defined(__3DS__) || defined(__NDS__) || defined(VITA) || defined(__PSP__) || defined(__WII__) || defined(__GAMECUBE__) || defined(__XBOX__) || defined(__PLAYDATE__)
    return 128;
#else
    return 384;
#endif
}

std::string ProjectSources::thumbnailPath(const RemoteProject &project, int width) {
    return OS::getScratchFolderLocation() + "assets/thumbs/" + project.source + "_" + project.id + "_" + std::to_string(width) + ".png";
}

std::string ProjectSources::safeFileName(const std::string &name) {
    std::string out;
    for (char c : name) {
        if (static_cast<unsigned char>(c) < 32 || std::string("/\\:*?\"<>|").find(c) != std::string::npos) continue;
        out += c;
    }
    constexpr size_t maxBytes = 80;
    if (out.size() > maxBytes) {
        size_t cut = maxBytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80)
            cut--;
        out.resize(cut);
    }
    const auto isTrim = [](char c) { return c == ' ' || c == '.'; };
    while (!out.empty() && isTrim(out.back()))
        out.pop_back();
    size_t start = 0;
    while (start < out.size() && isTrim(out[start]))
        start++;
    return out.substr(start);
}

std::string ProjectSources::pickBaseName(const RemoteProject &project, const std::string &extension) {
    if (const auto existing = InstallIndex::find(project.source, project.id))
        return existing->path.substr(0, existing->path.find_last_of('.'));

    const std::string root = OS::getScratchFolderLocation();
    std::string stem = safeFileName(project.name);
    if (stem.empty()) stem = "project";
    std::string base = stem;
    for (int n = 2; FileSystem::fileExists(root + base + "." + extension); n++)
        base = stem + " (" + std::to_string(n) + ")";
    return base;
}

bool ProjectSources::downloadToFile(NetContext &net, const std::string &url, const std::string &path, InstallProgress *progress, std::string &error, bool &cancelled, const std::string &requiredType) {
    const std::string part = path + ".part";
    FILE *file = std::fopen(part.c_str(), "wb");
    if (!file) {
        error = "Could not write " + part;
        return false;
    }

    HttpResponse response;
    HttpOptions options;
    options.cancelled = net.cancelled;
    bool totalSet = false;
    bool writeFailed = false;
    bool wrongType = false;
    cancelled = false;
    const bool ok = net.session.get(url, [&](const uint8_t *data, size_t len) {
        if (net.cancelled && net.cancelled()) {
            cancelled = true;
            return false;
        }
        if (!totalSet) {
            totalSet = true;
            const auto type = response.headers.find("content-type");
            if (!requiredType.empty() && (type == response.headers.end() || type->second.compare(0, requiredType.size(), requiredType) != 0)) {
                wrongType = true;
                return false;
            }
            const auto length = response.headers.find("content-length");
            if (progress && length != response.headers.end()) progress->setTotal(std::atol(length->second.c_str()));
        }
        if (std::fwrite(data, 1, len, file) != len) {
            writeFailed = true;
            return false;
        }
        if (progress) progress->addDone(static_cast<long>(len));
        return true; }, response, options);

    const bool closed = std::fclose(file) == 0;
    if (!ok || writeFailed || !closed) {
        std::remove(part.c_str());
        cancelled = cancelled || (net.cancelled && net.cancelled());
        error = wrongType ? "Unexpected content type" : writeFailed || !closed ? "Could not write " + part
                                                                               : response.error;
        return false;
    }
    FileSystem::renameFile(part, path);
    return FileSystem::fileExists(path);
}
#endif
