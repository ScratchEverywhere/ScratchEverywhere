#include "memoryWarning.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <log.hpp>
#include <memory_monitor.hpp>
#include <new>
#include <settings.hpp>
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

using MemoryMonitor::Category;

const char *categoryKey(Category category) {
    switch (category) {
    case Category::Images:
        return "ui.memory.category.images";
    case Category::Audio:
        return "ui.memory.category.audio";
    case Category::Fonts:
        return "ui.memory.category.fonts";
    case Category::Project:
        return "ui.memory.category.project";
    case Category::Code:
        return "ui.memory.category.code";
    case Category::BytecodeData:
        return "ui.memory.category.bytecodeData";
    case Category::Graphics:
        return "ui.memory.category.graphics";
    case Category::FreeHeap:
        return "ui.memory.category.freeHeap";
    case Category::Unknown:
    case Category::Count:
        break;
    }
    return "ui.memory.category.unknown";
}

UI::Color categoryColorImpl(Category category) {
    switch (category) {
    case Category::Images:
        return {255, 151, 46, 255};
    case Category::Audio:
        return {92, 201, 133, 255};
    case Category::Fonts:
        return {96, 165, 240, 255};
    case Category::Project:
        return {72, 214, 214, 255};
    case Category::Code:
        return {240, 112, 172, 255};
    case Category::BytecodeData:
        return {230, 200, 80, 255};
    case Category::Graphics:
        return {170, 130, 255, 255};
    case Category::FreeHeap:
        return {120, 150, 190, 255};
    case Category::Unknown:
    case Category::Count:
        break;
    }
    return {176, 176, 188, 255};
}

int percentOf(size_t part, size_t whole) {
    return whole ? static_cast<int>(100.0 * part / whole + 0.5) : 0;
}

std::string segmentText(const MemoryMonitor::Segment &segment, size_t total) {
    std::string text = TranslationManager::getTranslation("ui.memory.segment");
    const std::pair<const char *, std::string> values[] = {
        {"{name}", TranslationManager::getTranslation(categoryKey(segment.category))},
        {"{size}", MemoryMonitor::formatBytes(segment.bytes)},
        {"{percent}", std::to_string(percentOf(segment.bytes, total)) + "%"},
    };
    for (const auto &[key, value] : values) {
        for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size()))
            text.replace(at, std::string(key).size(), value);
    }
    return text;
}

class WarningMenu : public SettingsMenu {
  public:
    std::string usage;
    MemoryMonitor::Breakdown breakdown;
    MemoryMonitor::Breakdown secondary;
    std::string mainTitle, secondaryTitle;
    int answer = -1; // 1 continue, 0 stop

    void buildBar(UI::Builder &b, const MemoryMonitor::Breakdown &breakdown, const std::string &title) {
        if (breakdown.total == 0) return;

        b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::fit(),
                      .childDirection = UI::ChildDir::UpDown,
                      .childGap = 4,
                      .padding = UI::Padding::axis(20, 3),
                  },
                  [&] {
                      if (!title.empty()) {
                          b.text({
                              .text = title,
                              .fontId = 0,
                              .scale = 0.6f,
                              .color = {255, 255, 255, 255},
                          });
                      }
                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fixed(16),
                                    .childDirection = UI::ChildDir::LeftRight,
                                    .childGap = 2,
                                },
                                [&] {
                                    for (size_t i = 0; i < breakdown.count; i++) {
                                        const MemoryMonitor::Segment &segment = breakdown.segments[i];
                                        if (segment.bytes == 0) continue;
                                        const size_t weight = std::clamp<size_t>(segment.bytes * 1000 / breakdown.total, 1, 1000);
                                        b.element({
                                            .w = UI::Size::make(UI::SizeMode::Grow, static_cast<uint16_t>(weight)),
                                            .h = UI::Size::grow(),
                                            .color = categoryColorImpl(segment.category),
                                        });
                                    }
                                });

                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fit(),
                                    .childDirection = UI::ChildDir::Grid,
                                    .childGap = 12,
                                },
                                [&] {
                                    for (size_t i = 0; i < breakdown.count; i++) {
                                        const MemoryMonitor::Segment &segment = breakdown.segments[i];
                                        if (segment.bytes == 0) continue;
                                        b.element({
                                                      .w = UI::Size::fit(),
                                                      .h = UI::Size::fit(),
                                                      .childDirection = UI::ChildDir::LeftRight,
                                                      .childGap = 6,
                                                      .vAlign = UI::Align::Center,
                                                  },
                                                  [&] {
                                                      b.element({
                                                          .w = UI::Size::fixed(10),
                                                          .h = UI::Size::fixed(10),
                                                          .color = categoryColorImpl(segment.category),
                                                      });
                                                      b.text({
                                                          .text = segmentText(segment, breakdown.total),
                                                          .fontId = 0,
                                                          .scale = 0.6f,
                                                          .color = {255, 255, 255, 255},
                                                      });
                                                  });
                                    }
                                });
                  });
    }

    void build(UI::Builder &b) override {
        b.element({
                      .w = UI::Size::grow(),
                      .h = UI::Size::grow(),
                      .childDirection = UI::ChildDir::UpDown,
                  },
                  [&] {
                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fit(),
                                    .padding = UI::Padding::axis(20, 10),
                                    .hAlign = UI::Align::Center,
                                    .vAlign = UI::Align::Center,
                                },
                                [&] {
                                    b.text({
                                        .text = TranslationManager::getTranslation("ui.popup.lowMemory") + "\n" + usage,
                                        .fontId = 0,
                                        .scale = 0.8f,
                                        .color = {255, 255, 255, 255},
                                        .hAlign = UI::Align::Center,
                                    });
                                });

                      buildBar(b, breakdown, mainTitle);
                      buildBar(b, secondary, secondaryTitle);

                      b.element({
                                    .w = UI::Size::grow(),
                                    .h = UI::Size::fit(),
                                    .childDirection = UI::ChildDir::LeftRight,
                                    .childGap = 12,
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
    std::unique_ptr<UI::Pool> pool{new (std::nothrow) UI::Pool()};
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

std::string poolTitle(const std::string &pool, size_t used, size_t total) {
    std::string name = TranslationManager::getTranslation("ui.memory.pool." + pool);
    return fill(TranslationManager::getTranslation("ui.memory.pool.title"), {
                                                                                {"name", name},
                                                                                {"used", MemoryMonitor::formatBytes(used)},
                                                                                {"total", MemoryMonitor::formatBytes(total)},
                                                                            });
}

std::string warmupText() {
    OS::MemoryStats sample;
    sample.totalBytes = 9876543210u;
    sample.availableBytes = 1234567890u;
    std::string text = TranslationManager::getTranslation("ui.popup.lowMemory") + "\n\n" + usageText(sample) + "\n0123456789.,%/-: KMGiB";
    for (int c = 0; c < static_cast<int>(Category::Count); c++) {
        text += "\n" + segmentText({static_cast<Category>(c), 1234567890u}, 9876543210u);
    }
    for (const char *pool : {"main", "linear", "cdram", "secondary"})
        text += "\n" + TranslationManager::getTranslation(std::string("ui.memory.pool.") + pool);
    text += "\n" + poolTitle("secondary", 1234567890u, 9876543210u);
    return text;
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

UI::Color MemoryWarning::categoryColor(MemoryMonitor::Category category) { return categoryColorImpl(category); }
#endif

namespace {
bool showFreeHeap = false;
}

void MemoryWarning::refreshSettings() {
    const auto settings = SettingsManager::getConfigSettings();
    showFreeHeap = settings.contains("MemoryShowFreeHeap") && settings["MemoryShowFreeHeap"].is_boolean() && settings["MemoryShowFreeHeap"].get<bool>();
}

void MemoryWarning::setShowFreeHeap(bool show) {
    showFreeHeap = show;
}

nonstd::expected<void, std::string> MemoryWarning::prepare() {
    refreshSettings();
#ifdef ENABLE_MENU
    if (resident) return {};

    auto used = [] {
        OS::MemoryStats s;
        return OS::getMemoryStats(s) ? s.processBytes : size_t(0);
    };
    auto delta = [](size_t from, size_t to) { return to > from ? to - from : size_t(0); };

    const size_t m0 = used();
    resident.reset(new (std::nothrow) Resident());
    if (!resident || !resident->pool) {
        resident.reset();
        return nonstd::make_unexpected("not enough memory to build the memory warning menu");
    }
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
    return {};
#else
    return nonstd::make_unexpected("menus are disabled in this build");
#endif
}

void MemoryWarning::languageChanged() {
#ifdef ENABLE_MENU
    if (resident) buildForLanguage();
#endif
}

bool MemoryWarning::show() {
    using namespace MemoryMonitor;
    if (refresh() != Pressure::Critical) return false;

    releaseReserve();

#ifdef ENABLE_MENU
    if (resident) {
        resident->menu.usage = usageText(lastStats());
        resident->menu.breakdown = MemoryMonitor::breakdown(lastStats(), showFreeHeap);
        resident->menu.secondary = MemoryMonitor::breakdownSecondary(lastStats());
        resident->menu.mainTitle.clear();
        resident->menu.secondaryTitle.clear();
        if (resident->menu.secondary.total != 0) {
            const OS::MemoryStats &stats = lastStats();
            const size_t mainUsed = stats.totalBytes - std::min(stats.availableBytes, stats.totalBytes);
            const size_t secondaryUsed = stats.secondaryTotal - std::min(stats.secondaryAvailable, stats.secondaryTotal);
            resident->menu.mainTitle = poolTitle("main", mainUsed, stats.totalBytes);
            resident->menu.secondaryTitle = poolTitle(stats.secondaryName ? stats.secondaryName : "secondary", secondaryUsed, stats.secondaryTotal);
        }
        resident->menu.answer = -1;
        resident->rebuild();

        struct Paused {
#ifdef ENABLE_AUDIO
            bool wasPaused = Mixer::musicPaused.load(std::memory_order_relaxed);
            Paused() { Mixer::setAllStreamsPaused(true); }
            ~Paused() {
                if (!wasPaused) Mixer::setAllStreamsPaused(false);
            }
#endif
        } paused;

        auto drawFrame = [] {
            Render::beginFrame(1, 0, 0, 0);
            UI::Painter::render(resident->pool.get());
            Render::endFrame();
        };
        Renderer *renderer = Render::getGlobalRenderer();
        if (renderer) renderer->overlayRedraw = drawFrame;
        struct Release {
            Renderer *renderer;
            ~Release() {
                if (renderer) renderer->overlayRedraw = nullptr;
            }
        } release{renderer};

        while (Render::appShouldRun() && resident->menu.answer == -1) {
            Input::getInput();
            if (resident->builder.shouldRebuild()) resident->rebuild();
            resident->builder.input();
            drawFrame();
        }
        MenuManager::builder.dirty = true;
        return resident->menu.answer == 0;
    }
#endif
    Log::logCritical("Memory is almost full: " + describe(lastStats()), false);
    return false;
}
