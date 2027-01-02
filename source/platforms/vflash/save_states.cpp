#include <platforms/vflash/save_states.hpp>

#include <cinttypes>
#include <cstdio>
#include <log.hpp>
#include <os.hpp>
#include <runtime.hpp>
#include <save_state.hpp>
#include <timer.hpp>
#include <variant>
#include <vflash/input.h>
#include <vflash/save.h>

namespace VFlashSaveStates {
namespace {

enum class Request : uint8_t { None,
                               Save,
                               Load };

constexpr uint64_t kMessageMs = 2000;
// Making and restoring a snapshot holds several copies of it, and running out of memory would end the project.
constexpr size_t kMemoryMargin = 1024 * 1024;
constexpr size_t kSnapshotCopies = 8;

Request request = Request::None;
bool requestShown = false;
std::string text;
Timer textTimer(false, true);

void show(const std::string &newText) {
    text = newText;
    textTimer.start();
}

bool hasMemoryFor(size_t snapshotBytes) {
    OS::MemoryStats stats;
    return !OS::getMemoryStats(stats) || stats.availableBytes >= kMemoryMargin + snapshotBytes * kSnapshotCopies;
}

// Saves are mostly made of variables and lists.
size_t estimateSnapshotBytes() {
    size_t bytes = 0;
    for (const Sprite *sprite : Scratch::sprites) {
        bytes += 512;
        for (const auto &variable : sprite->variables) {
            bytes += 128;
            const auto *string = std::get_if<std::shared_ptr<const std::string>>(&variable.second.value);
            if (string && *string) bytes += (*string)->size();
            const Value *value = std::get_if<Value>(&variable.second.value);
            if (value) bytes += value->asString().size();
        }
        for (const auto &list : sprite->lists) {
            bytes += 128;
            for (const Value &item : list.second.items)
                bytes += 8 + item.asString().size();
        }
    }
    return bytes;
}

// Every disc has its project at the same path, so saves are told apart by the project's contents.
bool saveName(char (&name)[VFLASH_SAVE_NAME_MAX + 1]) {
    const uint64_t hash = RuntimeSaveState::projectContentHash();
    std::snprintf(name, sizeof(name), "se-%08" PRIx32 "%08" PRIx32, static_cast<uint32_t>(hash >> 32), static_cast<uint32_t>(hash));
    return hash != 0;
}

const char *cardError(int32_t error) {
    switch (error) {
    case VFLASH_SAVE_ERR_NO_CARD:
        return "No memory card";
    case VFLASH_SAVE_ERR_NOT_FOUND:
        return "No save for this project";
    case VFLASH_SAVE_ERR_IN_USE:
        return "Card is used by another game";
    case VFLASH_SAVE_ERR_FULL:
        return "Memory card is full";
    default:
        return "Memory card error";
    }
}

const char *save() {
    char name[VFLASH_SAVE_NAME_MAX + 1];
    if (!hasMemoryFor(estimateSnapshotBytes())) return "Not enough memory to save";
    if (!saveName(name)) return "Can't save this project";
    std::string snapshot;
    if (RuntimeSaveState::saveSnapshot(snapshot) != RuntimeSaveState::Result::Ok) return "Can't save this project";
    if (snapshot.size() > VFLASH_SAVE_SIZE_MAX) return "Save is too big for the card";
    Log::log("Saving " + std::to_string(snapshot.size()) + " bytes to the memory card as " + name);
    const int status = vflash_save_write(name, snapshot.data(), static_cast<uint32_t>(snapshot.size()));
    return status == VFLASH_SAVE_OK ? "Saved" : cardError(status);
}

const char *load() {
    char name[VFLASH_SAVE_NAME_MAX + 1];
    if (!saveName(name)) return cardError(VFLASH_SAVE_ERR_NOT_FOUND);
    int32_t size = vflash_save_size(name);
    if (size < 0) return cardError(size);
    if (!hasMemoryFor(static_cast<size_t>(size))) return "Not enough memory to load";
    std::string snapshot(static_cast<size_t>(size), '\0');
    size = vflash_save_read(name, &snapshot[0], static_cast<uint32_t>(snapshot.size()));
    if (size < 0) return cardError(size);
    snapshot.resize(static_cast<size_t>(size));
    const RuntimeSaveState::Result result = RuntimeSaveState::loadSnapshot(snapshot);
    if (result == RuntimeSaveState::Result::Ok) return "Loaded";
    Log::logWarning("Loading a save state failed with result " + std::to_string(static_cast<int>(result)));
    return "This save can't be loaded";
}

} // namespace

uint32_t filterButtons(uint32_t buttons) {
    constexpr uint32_t actions = VFLASH_BTN_GREEN | VFLASH_BTN_RED;
    constexpr uint32_t bothSides = VFLASH_BTN_YELLOW | VFLASH_BTN_BLUE;
    static uint32_t previous = 0;
    static uint32_t hidden = 0; // Stay hidden until released, even if the held buttons are released first
    const uint32_t pressed = buttons & ~previous;
    previous = buttons;
    hidden &= buttons;
    const bool both = (buttons & bothSides) == bothSides;
    if (both) hidden |= bothSides;
    if (both || (buttons & VFLASH_BTN_EXIT)) {
        hidden |= buttons & actions;
        if (request == Request::None && (pressed & actions)) {
            request = (pressed & VFLASH_BTN_GREEN) ? Request::Save : Request::Load;
            requestShown = false;
            show(request == Request::Save ? "Saving..." : "Loading...");
        }
    }
    return buttons & ~hidden;
}

void update() {
    if (request == Request::None) {
        if (!text.empty() && textTimer.getTimeMs() >= kMessageMs) text.clear();
        return;
    }
    if (!requestShown) return;
    const char *result = request == Request::Save ? save() : load();
    request = Request::None;
    Log::log(std::string("Memory card: ") + result);
    show(result);
}

const std::string &message() {
    return text;
}

void messageShown() {
    if (request != Request::None) requestShown = true;
}

} // namespace VFlashSaveStates
