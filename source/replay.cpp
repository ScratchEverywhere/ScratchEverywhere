#include "replay.hpp"

#ifdef SE_REPLAY_SUPPORTED

#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <input.hpp>
#include <log.hpp>
#include <mutex>
#include <os.hpp>
#include <se_json.hpp>
#include <set>
#include <thread>
#include <vector>

using Clock = std::chrono::steady_clock;

namespace {

struct KeyName {
    const char *scratch;
    const char *browser;
    int code;
};
constexpr KeyName SPECIAL_KEYS[] = {
    {"up arrow", "ArrowUp", 38}, {"down arrow", "ArrowDown", 40}, {"left arrow", "ArrowLeft", 37}, {"right arrow", "ArrowRight", 39}, {"space", " ", 32}, {"enter", "Enter", 13}, {"shift", "Shift", 16}, {"control", "Control", 17}, {"escape", "Escape", 27}, {"backspace", "Backspace", 8}, {"tab", "Tab", 9}, {"delete", "Delete", 46}};

std::string browserToScratchKey(const std::string &key) {
    for (const auto &k : SPECIAL_KEYS)
        if (key == k.browser) return k.scratch;
    std::string lower = key;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    return lower;
}

void scratchToBrowserKey(const std::string &name, std::string &key, int &code) {
    for (const auto &k : SPECIAL_KEYS) {
        if (name == k.scratch) {
            key = k.browser;
            code = k.code;
            return;
        }
    }
    key = name;
    code = 0;
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'a' && c <= 'z') code = 'A' + (c - 'a');
        else if (c >= '0' && c <= '9') code = c;
    }
}

bool replayActive = false;
bool recordActive = false;
std::string replayFile, replayId = "1", recordFile;
double budgetMs = 10000;

double framerate = 30;
int totalFrames = 0;
std::vector<int> passesPerFrame;
sejson::Doc replayDoc;
struct Event {
    int frame;
    sejson::Value data;
};
std::vector<Event> events;
size_t nextEvent = 0;
std::vector<std::string> answers;
size_t nextAnswer = 0;

int frameIndex = 0;
bool started = false;
bool finished = false;
double scriptMs = 0, hashMs = 0;
double drawMsFrame = 0, drawMsTotal = 0; // time inside DrawScopes: this frame, and all frames
int drifted = 0;
Clock::time_point wallStart;
std::string finalHash = "unfinished";
std::vector<std::string> checkpoints;

std::mutex outputMutex;
std::atomic<bool> inFrame{false};
std::atomic<double> scriptMsAtFrameStart{0};
std::atomic<int> framesDone{0};

std::set<std::string> heldKeys;
std::set<std::string> pulseKeys;
std::string extraStatus;

constexpr int CHECKPOINT_FRAMES[] = {1, 2, 3, 5, 8, 13, 20, 30, 50, 80, 120, 200, 300, 500, 800};

std::string jsNumber(double n) {
    if (std::isnan(n)) return "NaN";
    if (std::isinf(n)) return n < 0 ? "-Infinity" : "Infinity";
    if (n == 0) return "0";
    char buffer[64];
    auto result = std::to_chars(buffer, buffer + sizeof(buffer), n, std::chars_format::scientific);
    std::string text(buffer, result.ptr);
    const bool negative = text[0] == '-';
    if (negative) text.erase(0, 1);
    const size_t ePos = text.find('e');
    std::string digits = text.substr(0, ePos);
    const int exponent = std::atoi(text.c_str() + ePos + 1);
    digits.erase(std::remove(digits.begin(), digits.end(), '.'), digits.end());
    const int k = static_cast<int>(digits.size());
    const int nExp = exponent + 1;
    std::string out;
    if (k <= nExp && nExp <= 21) {
        out = digits + std::string(nExp - k, '0');
    } else if (0 < nExp && nExp <= 21) {
        out = digits.substr(0, nExp) + "." + digits.substr(nExp);
    } else if (-6 < nExp && nExp <= 0) {
        out = "0." + std::string(-nExp, '0') + digits;
    } else {
        const int e = nExp - 1;
        out = digits.substr(0, 1);
        if (k > 1) out += "." + digits.substr(1);
        out += std::string("e") + (e < 0 ? "-" : "+") + std::to_string(std::abs(e));
    }
    return negative ? "-" + out : out;
}

std::string roundedNumber(double n) {
    if (std::isfinite(n) && std::fabs(n) < 1e15) n = std::floor(n * 1000 + 0.5) / 1000;
    return jsNumber(n);
}

std::string valueText(const Value &value) {
    if (value.isBoolean()) return value.asString();
    if (value.isDouble()) return roundedNumber(value.numberRaw());
    const std::string text = value.asString();
    if (!text.empty()) {
        char *end = nullptr;
        const double parsed = std::strtod(text.c_str(), &end);
        const bool numeric = end != text.c_str() && *end == '\0' && text.find_first_of("xXpP") == std::string::npos &&
                             !std::isspace(static_cast<unsigned char>(text[0])) && text != "inf" && text != "-inf" && text != "nan";
        if (numeric && jsNumber(parsed) == text) return roundedNumber(parsed);
    }
    return text;
}

std::string commonFields(Sprite *s) {
    std::string out = std::to_string(s->currentCostume);
    const double effects[] = {s->colorEffect, s->fisheyeEffect, s->whirlEffect, s->pixelateEffect, s->mosaicEffect, s->brightnessEffect, s->ghostEffect};
    for (double e : effects)
        out += "\x1f" + roundedNumber(e);

    std::vector<std::string> vars, lists;
    for (auto &[id, var] : s->variables)
        vars.push_back(var.name + "=" + valueText(BlockExecutor::getVariableValueAs<Value>(&var)));
    for (auto &[id, list] : s->lists) {
        std::string text = list.name + "#" + std::to_string(list.items.size()) + "#";
        const size_t length = list.items.size();
        bool first = true;
        if (length > 10000) {
            for (size_t i = 0; i < 1000; i++) {
                const size_t index = static_cast<size_t>(std::floor(static_cast<double>(i) * (static_cast<double>(length) / 1000.0)));
                if (!first) text += "\x1e";
                first = false;
                text += valueText(list.items[index]);
            }
        } else {
            for (const Value &item : list.items) {
                if (!first) text += "\x1e";
                first = false;
                text += valueText(item);
            }
        }
        lists.push_back(std::move(text));
    }
    std::sort(vars.begin(), vars.end());
    std::sort(lists.begin(), lists.end());
    for (auto &v : vars)
        out += "\x1f" + v;
    for (auto &l : lists)
        out += "\x1f" + l;
    return out;
}

std::string stateHash() {
    std::vector<Sprite *> ordered;
    for (Sprite *sprite : Scratch::sprites)
        if (sprite != Scratch::stageSprite && !sprite->toDelete) ordered.push_back(sprite);
    std::stable_sort(ordered.begin(), ordered.end(), [](Sprite *a, Sprite *b) { return a->layer < b->layer; });

    std::vector<std::string> records;
    for (size_t i = 0; i < ordered.size(); i++) {
        Sprite *s = ordered[i];
        const char *style = s->rotationStyle == Sprite::ALL_AROUND ? "all around" : s->rotationStyle == Sprite::LEFT_RIGHT ? "left-right"
                                                                                                                           : "don't rotate";
        std::string record = std::string(s->isClone ? "clone" : "sprite") + "\x1f" + s->name + "\x1f" + roundedNumber(s->xPosition) + "\x1f" + roundedNumber(s->yPosition) + "\x1f" +
                             roundedNumber(s->rotation) + "\x1f" + (std::fabs(s->size) >= 1e15 ? jsNumber(s->size) : roundedNumber(s->size)) + "\x1f" + (s->visible ? "true" : "false") + "\x1f" + style + "\x1f" +
                             (s->draggable ? "true" : "false") + "\x1f" + std::to_string(i) + "\x1f" + commonFields(s);
        records.push_back(std::move(record));
    }
    std::sort(records.begin(), records.end());

    std::string text;
    if (Scratch::stageSprite) text = "stage\x1f"
                                     "Stage\x1f" +
                                     commonFields(Scratch::stageSprite);
    for (auto &r : records)
        text += "\x1d" + r;

    if (const char *dump = std::getenv("SE_REPLAY_STATE_DUMP")) {
        static bool written = false;
        if (!written) {
            written = true;
            std::ofstream(dump, std::ios::binary) << text;
        }
    }
    uint32_t hash = 2166136261u;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 16777619u;
    }
    char out[16];
    std::snprintf(out, sizeof(out), "%08x", hash);
    return out;
}

double msSince(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

std::string num(double v) {
    char b[32];
    std::snprintf(b, sizeof(b), "%.3f", v);
    return b;
}

void emitResult(const std::string &hash, int frames, const std::string &bound, double frameMs) {
    std::string checks;
    for (const auto &c : checkpoints)
        checks += (checks.empty() ? "" : ",") + c;
    if (!bound.empty()) checks += (checks.empty() ? "" : ",") + bound;
    std::printf("[PROJECT] %s | %s | %s | %s | %d/%d | %d | %s | %s\n", replayId.c_str(), num(scriptMs).c_str(), num(drawMsTotal).c_str(), num(frameMs).c_str(), frames, totalFrames, drifted, hash.c_str(), checks.c_str());
    std::printf("[PROJECT] DONE\n");
    std::fflush(stdout);
}

void fail(const std::string &message) {
    std::lock_guard<std::mutex> lock(outputMutex);
    if (finished) return;
    finished = true;
    std::printf("[PROJECT] %s | error | %s\n[PROJECT] DONE\n", replayId.c_str(), message.c_str());
    std::fflush(stdout);
}

void watchdog() {
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::lock_guard<std::mutex> lock(outputMutex);
        if (finished) return;
        if (!started || !inFrame.load()) continue;
        if (msSince(wallStart) < budgetMs + 3000) continue;
        finished = true;
        const int reached = framesDone.load();
        scriptMs = scriptMsAtFrameStart.load();
        const std::string bound = std::to_string(reached + 1) + ":" + num(scriptMs + 3000);
        emitResult("unfinished", reached, bound, scriptMs);
        std::_Exit(0);
    }
}

void finishReplay() {
    std::lock_guard<std::mutex> lock(outputMutex);
    if (finished) return;
    finished = true;
    const double frameMs = msSince(wallStart) - hashMs;
    emitResult(finalHash, frameIndex, "", frameMs);
    std::fflush(stdout);
    std::_Exit(0);
}

class ReplayInput : public InputDevice {
  public:
    std::array<int, 2> getTouchPosition() override { return {0, 0}; }

    void getInput() override {
        Input::inputKeys.clear();
        Input::inputButtons.clear();
        for (const auto &k : heldKeys)
            Input::inputKeys.push_back(k);
        for (const auto &k : pulseKeys)
            if (!heldKeys.count(k)) Input::inputKeys.push_back(k);
        pulseKeys.clear();
        if (!Input::inputKeys.empty()) Input::inputKeys.push_back("any");
        BlockExecutor::executeKeyHats();
        BlockExecutor::doSpriteClicking();
    }

    std::string openSoftwareKeyboard(const char *) override {
        if (nextAnswer < answers.size()) return answers[nextAnswer++];
        return "";
    }
};

void applyEvent(const sejson::Value &e) {
    const std::string type = e.value("type", "");
    if (type == "greenFlag") {
        Scratch::greenFlagClicked();
    } else if (type == "stop") {
        Scratch::stopClicked();
    } else if (type == "turbo") {
        Scratch::turbo = e.value("on", false);
    } else if (type == "key") {
        const std::string name = browserToScratchKey(e.value("key", ""));
        if (e.value("down", false)) heldKeys.insert(name);
        else heldKeys.erase(name);
    } else if (type == "mouse") {
        if (e.contains("x")) Input::mousePointer.x = static_cast<int>(std::lround(e["x"].get<double>()));
        if (e.contains("y")) Input::mousePointer.y = static_cast<int>(std::lround(e["y"].get<double>()));
        Input::mousePointer.isMoving = true;
        if (e.contains("down")) {
            Input::mousePointer.isPressed = e["down"].get<bool>();
            if (!Input::mousePointer.isPressed) Input::mousePointer.heldFrames = 0;
            const int button = e.value("button", 0);
            Input::mousePointer.mouseButton = button == 2 ? Input::Mouse::RIGHT : button == 1 ? Input::Mouse::MIDDLE
                                                                                              : Input::Mouse::LEFT;
        }
    } else if (type == "wheel") {
        const double dy = e.value("dy", 0.0);
        if (dy < 0) pulseKeys.insert("up arrow");
        else if (dy > 0) pulseKeys.insert("down arrow");
    } else if (type == "variable") {
        Sprite *target = Scratch::stageSprite;
        if (!e["target"].is_null()) {
            const std::string name = e["target"].get<std::string>();
            for (Sprite *s : Scratch::sprites)
                if (!s->isClone && s->name == name) {
                    target = s;
                    break;
                }
        }
        if (target) {
            auto it = target->variables.find(e.value("id", ""));
            if (it != target->variables.end()) {
                const sejson::Value v = e["value"];
                if (v.is_number()) it->second.value = Value(v.get<double>());
                else if (v.is_boolean()) it->second.value = Value(v.get<bool>());
                else if (v.is_string()) it->second.value = Value(v.get<std::string>());
            }
        }
    }
}

sejson::Mut recEvents = sejson::Mut::array();
std::vector<int> recPasses;
int recFrame = 0;
int recPassCount = 0;
std::set<std::string> recKeys;
int recMouseX = 0, recMouseY = 0;
bool recMouseDown = false, recMouseInit = false;
bool recWritten = false;

void recordKey(const std::string &key, int code, bool down) {
    sejson::Mut e = recEvents.push_object();
    e["type"] = "key";
    e["frame"] = recFrame;
    e["key"] = key;
    e["keyCode"] = code;
    e["down"] = down;
}

void writeRecording() {
    if (recordFile.empty()) return;
    sejson::Mut out = sejson::Mut::object();
    out["framerate"] = Scratch::FPS;
    out["frames"] = recPasses.size();
    sejson::Mut passes = out["passes"].set_array();
    for (const int pass : recPasses)
        passes.push_back(pass);
    out["inputs"] = recEvents;
    std::ofstream file(recordFile);
    file << out.dump();
}

} // namespace

namespace Replay {

static int drawDepth = 0;

DrawScope::DrawScope() {
    counted = replayActive && inFrame.load();
    active = counted && drawDepth == 0;
    if (counted) drawDepth++;
    if (active) startNs = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
}

DrawScope::~DrawScope() {
    if (counted) drawDepth--;
    if (!active) return;
    const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
    drawMsFrame += static_cast<double>(now - startNs) / 1e6;
}

bool replaying() { return replayActive; }
bool recording() { return recordActive; }

void configure(const std::string &file, const std::string &id, double budget, const std::string &record) {
    replayFile = file;
    replayActive = !file.empty();
    if (!id.empty()) replayId = id;
    if (budget > 0) budgetMs = budget;
    recordFile = record;
    recordActive = !record.empty() && !replayActive;
}

bool begin() {
    if (recordActive) {
        {
            sejson::Mut e = recEvents.push_object();
            e["type"] = "greenFlag";
            e["frame"] = 0;
        }
        std::atexit([] { finishRecording(); });
        return true;
    }
    if (!replayActive) return true;

    std::ifstream file(replayFile);
    if (!file) {
        fail("cannot open " + replayFile);
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    replayDoc = sejson::Doc::parse(text);
    const sejson::Value rec = replayDoc.root();
    if (!rec.is_object() || !rec["passes"].is_array() || !rec["inputs"].is_array()) {
        fail("bad recording: expected an object with \"passes\" and \"inputs\" arrays");
        return false;
    }
    framerate = rec.value("framerate", 30.0);
    totalFrames = rec.value("frames", 0);
    for (const sejson::Value pass : rec["passes"])
        passesPerFrame.push_back(pass.get<int>());
    for (const sejson::Value input : rec["inputs"]) {
        events.push_back({input.value("frame", 0), input});
        if (input.value("type", "") == "answer") answers.push_back(input.value("text", ""));
    }
    std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.frame < b.frame; });

    Input::destroyGlobalInputDevice();
    Input::setGlobalInputDevice(new ReplayInput());
    Input::mousePointer.x = 0;
    Input::mousePointer.y = 0;
    Input::mousePointer.isPressed = false;
    Input::mousePointer.isMoving = true;
    Input::mousePointer.heldFrames = 0;

    srand(1);
    fastRandomSeed(1);
    fastRandomSeedSfc32(1);
    std::thread(watchdog).detach();
    return true;
}

std::pair<bool, bool> stepFrame() {
    if (finished) {
        OS::toExit = true;
        return {false, false};
    }
    if (!started) {
        started = true;
        wallStart = Clock::now();
    }

    const bool outOfFrames = frameIndex >= totalFrames;
    const bool outOfBudget = frameIndex > 0 && msSince(wallStart) >= budgetMs;
    if (outOfFrames || outOfBudget) {
        finishReplay();
        OS::toExit = true;
        return {false, false};
    }

    const int f = frameIndex;
    const int64_t intervalMs = static_cast<int64_t>(1000.0 / framerate);
    constexpr int64_t EPOCH_2025_01_01_12 = 1735732800000LL;
    Replay::clockNs.store(1000000000000LL + static_cast<int64_t>(f) * static_cast<int64_t>(1000000000.0 / framerate));
    TimeSE::setVirtualUnixMs(EPOCH_2025_01_01_12 + static_cast<int64_t>(f) * intervalMs);

    scriptMsAtFrameStart.store(scriptMs);
    inFrame.store(true);
    const auto frameStart = Clock::now();

    while (nextEvent < events.size() && events[nextEvent].frame <= f)
        applyEvent(events[nextEvent++].data);
    Input::getInput();
    BlockExecutor::executeWhenGreaterThanHats();

    const int wanted = f < static_cast<int>(passesPerFrame.size()) ? passesPerFrame[f] : 1;
    int ran = 0;
    for (; ran < wanted; ran++) {
        if (BlockExecutor::threads.empty() && BytecodeExecutor::threads.empty()) break;
        BytecodeExecutor::fastPassesLeft = wanted - ran - 1;
        BytecodeExecutor::fastPassesTaken = 0;
        BlockExecutor::runThreads();
        BytecodeExecutor::runThreads();
        ran += static_cast<int>(BytecodeExecutor::fastPassesTaken);
        if (Scratch::shouldStop) break;
    }
    BytecodeExecutor::fastPassesLeft = -1;
    BlockExecutor::cleanupSprites();
    if (ran != wanted) drifted++;

    {
        const double frameElapsed = msSince(frameStart);
        const double drawThisFrame = std::min(drawMsFrame, frameElapsed);
        scriptMs += frameElapsed - drawThisFrame;
        drawMsTotal += drawThisFrame;
        drawMsFrame = 0;
    }
    inFrame.store(false);
    frameIndex++;
    framesDone.store(frameIndex);

    const bool last = frameIndex == totalFrames;
    const bool atCheckpoint = last || std::find(std::begin(CHECKPOINT_FRAMES), std::end(CHECKPOINT_FRAMES), frameIndex) != std::end(CHECKPOINT_FRAMES);
    if (atCheckpoint) {
        const auto hashStart = Clock::now();
        const std::string hash = stateHash();
        hashMs += msSince(hashStart);
        std::lock_guard<std::mutex> lock(outputMutex);
        checkpoints.push_back(std::to_string(frameIndex) + ":" + num(scriptMs) + ":" + hash);
        finalHash = hash;
    }
    if (Scratch::shouldStop) {
        finishReplay();
        OS::toExit = true;
        return {false, false};
    }
    return {true, false};
}

void recordFrameInputs() {
    if (!recordActive) return;
    std::set<std::string> now;
    for (const auto &k : Input::inputKeys)
        if (k != "any") now.insert(k);
    for (const auto &k : now) {
        if (recKeys.count(k)) continue;
        std::string key;
        int code;
        scratchToBrowserKey(k, key, code);
        recordKey(key, code, true);
    }
    for (const auto &k : recKeys) {
        if (now.count(k)) continue;
        std::string key;
        int code;
        scratchToBrowserKey(k, key, code);
        recordKey(key, code, false);
    }
    recKeys = now;

    const int x = Input::mousePointer.x, y = Input::mousePointer.y;
    const bool down = Input::mousePointer.isPressed;
    if (!recMouseInit || x != recMouseX || y != recMouseY || down != recMouseDown) {
        sejson::Mut e = sejson::Mut::object();
        e["type"] = "mouse";
        e["frame"] = recFrame;
        e["x"] = x;
        e["y"] = y;
        if (down != recMouseDown) {
            e["down"] = down;
            e["button"] = Input::mousePointer.mouseButton == Input::Mouse::RIGHT ? 2 : Input::mousePointer.mouseButton == Input::Mouse::MIDDLE ? 1
                                                                                                                                               : 0;
        }
        if (recMouseInit || x != 0 || y != 0 || down) recEvents.push_back(e);
        recMouseX = x;
        recMouseY = y;
        recMouseDown = down;
        recMouseInit = true;
    }
    if (Input::mouseScrollDelta != 0) {
        sejson::Mut e = recEvents.push_object();
        e["type"] = "wheel";
        e["frame"] = recFrame;
        e["dx"] = 0;
        e["dy"] = -100 * Input::mouseScrollDelta;
    }
    recPassCount = 0;
}

void recordPass() {
    if (recordActive) recPassCount++;
}

void recordFrameEnd() {
    if (!recordActive) return;
    recPasses.push_back(recPassCount);
    recFrame++;
    if (recFrame % 300 == 0) writeRecording();
}

void finishRecording() {
    if (!recordActive || recWritten) return;
    recWritten = true;
    writeRecording();
}

} // namespace Replay

#endif
