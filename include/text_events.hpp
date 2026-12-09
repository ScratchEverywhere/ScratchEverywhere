#pragma once
#include <cstdint>
#include <string>

enum class TextKey : uint8_t {
    Left,
    Right,
    Up,
    Down,
    Home,
    End,
    Backspace,
    Delete,
    Enter,
    Escape,
    Tab,
    A,
    C,
    V,
    X,
};

namespace TextMod {
constexpr uint8_t Shift = 1 << 0;
constexpr uint8_t Shortcut = 1 << 1; // ctrl/cmd
constexpr uint8_t Word = 1 << 2;     // ctrl/option
} // namespace TextMod

struct TextEvent {
    enum class Type : uint8_t { Text,
                                Key };
    Type type = Type::Text;
    std::string text;
    TextKey key = TextKey::Left;
    uint8_t mods = 0;
};
