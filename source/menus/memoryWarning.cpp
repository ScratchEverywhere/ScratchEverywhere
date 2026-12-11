#include "memoryWarning.hpp"
#include <exception>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <string>
#ifdef ENABLE_MENU
#include "menuManager.hpp"
#include "settingsMenu.hpp"
#include <font_atlas.hpp>
#include <input.hpp>
#include <memory>
#include <renderer.hpp>
#include <text.hpp>
#include <translation.hpp>
#include <ui/ui.hpp>
#include <utf8.hpp>
#endif

#ifdef ENABLE_MENU
namespace {

class WarningMenu : public SettingsMenu {
  public:
    std::string usage;
    int answer = -1; // 1 continue, 0 stop

    void build(UI::Builder &b) override {
        b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::grow(),
                      .childDirection = UI::ChildDir::UpDown,
                  },
                  [&] {
                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::grow(),
                                    .padding = UI::Padding::all(20),
                                    .hAlign = UI::Align::Center,
                                    .vAlign = UI::Align::Center,
                                },
                                [&] {
                                    b.text({
                                        .text = TranslationManager::getTranslation("ui.popup.lowMemory") + "\n\n" + usage,
                                        .fontId = 0,
                                        .color = {255, 255, 255, 255},
                                        .hAlign = UI::Align::Center,
                                    });
                                });

                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fit(),
                                    .childDirection = UI::ChildDir::UpDown,
                                    .childGap = 8,
                                    .padding = UI::Padding::axis(10, 10),
                                    .hAlign = UI::Align::Center,
                                    .vAlign = UI::Align::Center,
                                },
                                [&] {
                                    button(b, "ui.popup.continue", [this] { answer = 1; });
                                    button(b, "ui.popup.stopProject", [this] { answer = 0; });
                                });
                  });
    }
};

struct Resident {
    std::unique_ptr<UI::Pool> pool = std::make_unique<UI::Pool>();
    UI::Builder builder;
    WarningMenu menu;
    bool useMenuFont = false;

    void loadFonts() const {
        if (useMenuFont) UI::Theme::loadMenuFonts();
        else UI::Theme::loadIngameFonts();
    }

    void rebuild() {
        const auto savedFonts = UI::Theme::fonts;
        loadFonts();

        builder.dirty = true;
        builder.shouldRebuild();
        builder.begin(pool.get());
        builder.keyboardNav = true;
        builder.element({
                            .w = UI::Size::grow(),
                            .h = UI::Size::grow(),
                            .childDirection = UI::ChildDir::UpDown,
                            .color = {68, 44, 66, 255},
                        },
                        [&] {
                            builder.element({
                                                .w = UI::Size::grow(),
                                                .h = UI::Size::grow(),
                                                .childDirection = UI::ChildDir::UpDown,
                                                .color = {118, 75, 114, 255},
                                            },
                                            [&] { menu.build(builder); });
                        });
        builder.end();
        builder.layout();

        UI::Theme::fonts = savedFonts;
    }
};

std::unique_ptr<Resident> resident;

std::string fill(std::string text, std::initializer_list<std::pair<const char *, std::string>> values) {
    for (const auto &[name, value] : values) {
        const std::string key = std::string("{") + name + "}";
        for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
            text.replace(at, key.size(), value);
    }
    return text;
}

std::string usageText(const OS::MemoryStats &stats) {
    const size_t avail = std::min(stats.availableBytes, stats.totalBytes);
    const size_t used = stats.totalBytes - avail;
    const int percent = stats.totalBytes ? static_cast<int>(100.0 * used / stats.totalBytes + 0.5) : 0;
    return fill(TranslationManager::getTranslation("ui.memory.usage"), {
                                                                           {"used", MemoryMonitor::formatBytes(used)},
                                                                           {"total", MemoryMonitor::formatBytes(stats.totalBytes)},
                                                                           {"available", MemoryMonitor::formatBytes(avail)},
                                                                           {"percent", std::to_string(percent) + "%"},
                                                                       });
}

std::string warmupText() {
    OS::MemoryStats sample;
    sample.totalBytes = 9876543210u;
    sample.availableBytes = 1234567890u;
    return TranslationManager::getTranslation("ui.popup.lowMemory") + "\n\n" + usageText(sample) + "\n0123456789.,%/-: KMGiB";
}

bool fontCovers(const std::string &fontPath, const std::string &text) {
    auto atlas = FontManager::acquire(OS::getRomFSLocation() + fontPath + ".ttf");
    if (!atlas || !atlas->isValid()) return true;
    for (const uint32_t cp : utf8::decode(text)) {
        if (cp <= 0x20) continue;
        if (stbtt_FindGlyphIndex(&atlas->info, static_cast<int>(cp)) == 0) return false;
    }
    return true;
}

std::string ingameSansPath() {
    const auto saved = UI::Theme::fonts;
    UI::Theme::loadIngameFonts();
    std::string path = UI::Theme::fonts[0];
    UI::Theme::fonts = saved;
    return path;
}

void buildForLanguage() {
    resident->menu.usage = usageText({});
    resident->useMenuFont = false;
    resident->rebuild();
    if (!fontCovers(ingameSansPath(), warmupText())) {
        Log::log("The ingame font can't draw this language, so the memory warning uses the menu font.");
        resident->useMenuFont = true;
        resident->rebuild();
    }
}
} // namespace
#endif

bool MemoryWarning::prepare() {
#ifdef ENABLE_MENU
    if (resident) return true;
    try {
        auto used = [] {
            OS::MemoryStats s;
            return OS::getMemoryStats(s) ? s.processBytes : size_t(0);
        };
        auto delta = [](size_t from, size_t to) { return to > from ? to - from : size_t(0); };

        const size_t m0 = used();
        resident = std::make_unique<Resident>();
        const size_t m1 = used();
        buildForLanguage();
        const size_t m2 = used();

        size_t textCost = 0;
        {
            const auto savedFonts = UI::Theme::fonts;
            resident->loadFonts();
            const std::string warningFont = UI::Theme::fonts[0];
            UI::Theme::fonts = savedFonts;
            auto extra = createTextObject(warmupText(), 0, 0, warningFont);
            extra->setScale(resident->builder.scale);
            textCost = delta(m2, used());
        }

        if (m0 != 0) {
            Log::log("Memory warning menu: pool " + std::to_string(delta(m0, m1) / 1024) + " KiB, built " + std::to_string(delta(m1, m2) / 1024) + " KiB (font + text), one more text object " + std::to_string(textCost / 1024) + " KiB");
            MemoryMonitor::setWarningCost(textCost * 2);
        }
        return true;
    } catch (const std::exception &) {
        resident.reset();
        Log::logWarning("Couldn't build the memory warning menu.");
        return false;
    }
#else
    return false;
#endif
}

void MemoryWarning::languageChanged() {
#ifdef ENABLE_MENU
    if (!resident) return;
    try {
        buildForLanguage();
    } catch (const std::exception &) {
        Log::logWarning("Couldn't rebuild the memory warning menu for the new language.");
    }
#endif
}

bool MemoryWarning::show() {
    using namespace MemoryMonitor;
    if (refresh() != Pressure::Critical) return false;

    releaseReserve();

    try {
        const std::string usage = describe(lastStats());
#ifdef ENABLE_MENU
        if (resident) {
            resident->menu.usage = usageText(lastStats());
            resident->menu.answer = -1;
            resident->rebuild();

            while (Render::appShouldRun() && resident->menu.answer == -1) {
                Render::beginFrame(1, 0, 0, 0);
                Input::getInput();
                if (resident->builder.shouldRebuild()) resident->rebuild();
                resident->builder.input();
                UI::Painter::render(resident->pool.get());
                Render::endFrame();
            }
            MenuManager::builder.dirty = true;
            return resident->menu.answer == 0;
        }
#endif
        Log::logCritical("Memory is almost full: " + usage, false);
        return false;
    } catch (const std::exception &) {
        try {
            Log::logCritical("Memory is almost full. The project may crash or run badly.", false);
        } catch (...) {
        }
        return false;
    }
}
