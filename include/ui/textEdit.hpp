#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <text_events.hpp>

namespace UI {

struct TextEdit {
    size_t cursor = 0;
    size_t anchor = 0;
    float scrollX = 0.0f;

    uint32_t lastActivityMs = 0;

    bool hasSelection() const { return cursor != anchor; }
    size_t selStart() const { return cursor < anchor ? cursor : anchor; }
    size_t selEnd() const { return cursor < anchor ? anchor : cursor; }

    enum class Result : uint8_t {
        None,
        Moved,
        Changed,
        Submit,
        Cancel,
    };

    bool syncExternal(const std::string &text);
    void clamp(const std::string &text);

    void moveTo(size_t pos, bool extendSelection);
    void selectAll(const std::string &text);
    void selectWordAt(const std::string &text, size_t pos);

    bool insert(std::string &value, std::string_view text);
    bool eraseSelection(std::string &value);

    Result key(std::string &value, TextKey key, uint8_t mods);
    bool press(const std::string &value, size_t hit, uint32_t nowMs);

    static size_t prevBoundary(std::string_view s, size_t pos);
    static size_t nextBoundary(std::string_view s, size_t pos);
    static size_t wordLeft(std::string_view s, size_t pos);
    static size_t wordRight(std::string_view s, size_t pos);

  private:
    uint32_t lastPressMs = 0;
    int clickCount = 0;
    size_t lastPressHit = 0;
    std::string synced;
    bool hasSynced = false;
};

} // namespace UI
