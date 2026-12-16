#include "textEdit.hpp"
#include <algorithm>
#include <input.hpp>

namespace UI {

namespace {

bool isContinuation(unsigned char c) { return (c & 0xC0) == 0x80; }

bool isWordByte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

constexpr uint32_t DOUBLE_CLICK_MS = 400;

} // namespace

size_t TextEdit::prevBoundary(std::string_view s, size_t pos) {
    if (pos == 0) return 0;
    size_t i = std::min(pos, s.size()) - 1;
    while (i > 0 && isContinuation(static_cast<unsigned char>(s[i])))
        i--;
    return i;
}

size_t TextEdit::nextBoundary(std::string_view s, size_t pos) {
    if (pos >= s.size()) return s.size();
    size_t i = pos + 1;
    while (i < s.size() && isContinuation(static_cast<unsigned char>(s[i])))
        i++;
    return i;
}

size_t TextEdit::wordLeft(std::string_view s, size_t pos) {
    size_t i = std::min(pos, s.size());
    while (i > 0 && !isWordByte(static_cast<unsigned char>(s[prevBoundary(s, i)])))
        i = prevBoundary(s, i);
    while (i > 0 && isWordByte(static_cast<unsigned char>(s[prevBoundary(s, i)])))
        i = prevBoundary(s, i);
    return i;
}

size_t TextEdit::wordRight(std::string_view s, size_t pos) {
    size_t i = std::min(pos, s.size());
    while (i < s.size() && isWordByte(static_cast<unsigned char>(s[i])))
        i = nextBoundary(s, i);
    while (i < s.size() && !isWordByte(static_cast<unsigned char>(s[i])))
        i = nextBoundary(s, i);
    return i;
}

void TextEdit::clamp(const std::string &text) {
    cursor = std::min(cursor, text.size());
    anchor = std::min(anchor, text.size());
}

bool TextEdit::syncExternal(const std::string &text) {
    if (!hasSynced) {
        hasSynced = true;
        synced = text;
        clamp(text);
        return false;
    }
    if (text == synced) {
        clamp(text);
        return false;
    }
    synced = text;
    cursor = anchor = text.size();
    return true;
}

void TextEdit::moveTo(size_t pos, bool extendSelection) {
    cursor = pos;
    if (!extendSelection) anchor = pos;
}

void TextEdit::selectAll(const std::string &text) {
    anchor = 0;
    cursor = text.size();
}

void TextEdit::selectWordAt(const std::string &text, size_t pos) {
    pos = std::min(pos, text.size());
    const size_t probe = pos < text.size() ? pos : prevBoundary(text, pos);
    if (probe >= text.size() || !isWordByte(static_cast<unsigned char>(text[probe]))) {
        anchor = cursor = pos;
        return;
    }
    size_t start = pos;
    while (start > 0 && isWordByte(static_cast<unsigned char>(text[prevBoundary(text, start)])))
        start = prevBoundary(text, start);
    size_t end = pos;
    while (end < text.size() && isWordByte(static_cast<unsigned char>(text[end])))
        end = nextBoundary(text, end);
    anchor = start;
    cursor = end;
}

bool TextEdit::eraseSelection(std::string &value) {
    clamp(value);
    if (!hasSelection()) return false;
    const size_t start = selStart();
    value.erase(start, selEnd() - start);
    cursor = anchor = start;
    return true;
}

bool TextEdit::insert(std::string &value, std::string_view text) {
    std::string clean;
    clean.reserve(text.size());
    for (char c : text) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 32 || u == 127) continue;
        clean += c;
    }
    if (clean.empty()) return false;

    clamp(value);
    eraseSelection(value);
    value.insert(cursor, clean);
    cursor += clean.size();
    anchor = cursor;
    synced = value;
    hasSynced = true;
    return true;
}

TextEdit::Result TextEdit::key(std::string &value, TextKey key, uint8_t mods) {
    clamp(value);
    const bool shift = (mods & TextMod::Shift) != 0;
    const bool shortcut = (mods & TextMod::Shortcut) != 0;
    const bool word = (mods & TextMod::Word) != 0;

    const auto changed = [&] {
        synced = value;
        hasSynced = true;
        return Result::Changed;
    };

    switch (key) {
    case TextKey::Enter:
        return Result::Submit;
    case TextKey::Escape:
    case TextKey::Tab:
        return Result::Cancel;

    case TextKey::Left:
        moveTo((!shift && hasSelection()) ? selStart() : (word ? wordLeft(value, cursor) : prevBoundary(value, cursor)), shift);
        return Result::Moved;
    case TextKey::Right:
        moveTo((!shift && hasSelection()) ? selEnd() : (word ? wordRight(value, cursor) : nextBoundary(value, cursor)), shift);
        return Result::Moved;
    case TextKey::Home:
    case TextKey::Up:
        moveTo(0, shift);
        return Result::Moved;
    case TextKey::End:
    case TextKey::Down:
        moveTo(value.size(), shift);
        return Result::Moved;

    case TextKey::A:
        if (!shortcut) return Result::None;
        selectAll(value);
        return Result::Moved;

    case TextKey::C:
    case TextKey::X:
        if (!shortcut || !hasSelection()) return Result::None;
        Input::setClipboardText(value.substr(selStart(), selEnd() - selStart()));
        if (key == TextKey::C) return Result::None;
        eraseSelection(value);
        return changed();

    case TextKey::V:
        if (!shortcut) return Result::None;
        return insert(value, Input::getClipboardText()) ? Result::Changed : Result::None;

    case TextKey::Backspace:
        if (hasSelection()) {
            eraseSelection(value);
        } else if (cursor > 0) {
            const size_t start = word ? wordLeft(value, cursor) : prevBoundary(value, cursor);
            value.erase(start, cursor - start);
            cursor = anchor = start;
        } else {
            return Result::None;
        }
        return changed();

    case TextKey::Delete:
        if (hasSelection()) {
            eraseSelection(value);
        } else if (cursor < value.size()) {
            const size_t end = word ? wordRight(value, cursor) : nextBoundary(value, cursor);
            value.erase(cursor, end - cursor);
        } else {
            return Result::None;
        }
        return changed();
    }
    return Result::None;
}

bool TextEdit::press(const std::string &value, size_t hit, uint32_t nowMs) {
    clamp(value);
    hit = std::min(hit, value.size());

    if (nowMs - lastPressMs < DOUBLE_CLICK_MS && clickCount > 0 && (hit > lastPressHit ? hit - lastPressHit : lastPressHit - hit) <= 2) clickCount = (clickCount % 3) + 1;
    else clickCount = 1;
    lastPressMs = nowMs;
    lastPressHit = hit;
    lastActivityMs = nowMs;

    if (clickCount == 2) {
        selectWordAt(value, hit);
        return false;
    }
    if (clickCount == 3) {
        selectAll(value);
        return false;
    }
    cursor = anchor = hit;
    return true;
}

} // namespace UI
