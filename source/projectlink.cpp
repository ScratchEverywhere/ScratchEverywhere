#ifdef ENABLE_DOWNLOAD
#include "projectlink.hpp"
#include <algorithm>
#include <cctype>
#include <string_view>
#include <vector>

namespace {

bool allOf(std::string_view text, int (*pred)(int)) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [&](unsigned char c) { return pred(c) != 0; });
}

bool isScratchId(std::string_view text) { return text.size() <= 10 && allOf(text, isdigit); }
bool isScratchBoxId(std::string_view text) { return text.size() == 12 && allOf(text, isalnum); }

std::string_view trim(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
    return text;
}

std::string lower(std::string_view text) {
    std::string out(text);
    for (char &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

bool startsWithNoCase(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && lower(text.substr(0, prefix.size())) == prefix;
}

} // namespace

std::optional<ProjectLink> ProjectLinks::parse(const std::string &input) {
    std::string_view text = trim(input);
    if (text.empty()) return std::nullopt;

    if (text.find_first_of("./") == std::string_view::npos) {
        if (isScratchBoxId(text)) return ProjectLink{ProjectSource::ScratchBox, std::string(text)};
        if (isScratchId(text)) return ProjectLink{ProjectSource::Scratch, std::string(text)};
        return std::nullopt;
    }

    for (const std::string_view scheme : {"https://", "http://"}) {
        if (startsWithNoCase(text, scheme)) {
            text.remove_prefix(scheme.size());
            break;
        }
    }
    text = text.substr(0, text.find_first_of("?#"));

    const size_t slash = text.find('/');
    std::string host = lower(text.substr(0, slash));
    if (host.rfind("www.", 0) == 0) host.erase(0, 4);

    std::vector<std::string_view> segments;
    for (std::string_view rest = slash == std::string_view::npos ? std::string_view() : text.substr(slash + 1); !rest.empty();) {
        const size_t next = rest.find('/');
        const std::string_view part = rest.substr(0, next);
        if (!part.empty()) segments.push_back(part);
        if (next == std::string_view::npos) break;
        rest.remove_prefix(next + 1);
    }

    const auto at = [&](size_t i) { return i < segments.size() ? segments[i] : std::string_view(); };

    if (host == "scratch.mit.edu" || host == "api.scratch.mit.edu") {
        if (at(0) == "projects" && isScratchId(at(1))) return ProjectLink{ProjectSource::Scratch, std::string(at(1))};
    } else if (host == "projects.scratch.mit.edu") {
        if (isScratchId(at(0))) return ProjectLink{ProjectSource::Scratch, std::string(at(0))};
    } else if (host == "scratchbox.dev") {
        const size_t base = at(0) == "api" ? 1 : 0;
        if (at(base) == "project" && isScratchBoxId(at(base + 1))) return ProjectLink{ProjectSource::ScratchBox, std::string(at(base + 1))};
    }
    return std::nullopt;
}
#endif
