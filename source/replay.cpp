#include "replay.hpp"

#include "blockExecutor.hpp"
#include "bytecode_executor.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <audiostack.hpp>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem.hpp>
#include <fstream>
#include <input.hpp>
#include <log.hpp>
#include <map>
#include <os.hpp>
#include <overlay.hpp>
#include <renderer.hpp>
#include <se_json.hpp>
#include <set>
#include <speech_manager.hpp>
#include <thread.hpp>
#include <timer.hpp>
#include <translation.hpp>
#include <unordered_map>
#include <unordered_set>
#include <unzip.hpp>
#include <vector>

#ifdef ENABLE_MENU
#include "menuManager.hpp"
#include "popupMenu.hpp"
#include <theme.hpp>
#endif

namespace {

struct KeyName {
    const char *scratch;
    const char *browser;
    int code;
};
constexpr KeyName SPECIAL_KEYS[] = {
    {"up arrow", "ArrowUp", 38}, {"down arrow", "ArrowDown", 40}, {"left arrow", "ArrowLeft", 37}, {"right arrow", "ArrowRight", 39}, {"space", " ", 32}, {"enter", "Enter", 13}, {"shift", "Shift", 16}, {"control", "Control", 17}, {"escape", "Escape", 27}, {"backspace", "Backspace", 8}, {"tab", "Tab", 9}, {"delete", "Delete", 46}, {"insert", "Insert", 45}, {"home", "Home", 36}, {"end", "End", 35}, {"page up", "PageUp", 33}, {"page down", "PageDown", 34}, {"caps lock", "CapsLock", 20}, {"scroll lock", "ScrollLock", 145}};

std::string browserToScratchKey(const std::string &key) {
    for (const auto &k : SPECIAL_KEYS)
        if (key == k.browser) return k.scratch;
    std::string lower = key;
    std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
    return lower;
}

bool isScratchKey(const std::string &name) {
    static const std::set<std::string> named = {"space", "up arrow", "down arrow", "left arrow", "right arrow", "enter"};
    const auto characters = std::count_if(name.begin(), name.end(), [](char c) { return (c & 0xC0) != 0x80; });
    return characters == 1 || named.count(name) != 0;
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
std::set<int> unpolledFrames;
std::unordered_map<int, std::vector<double>> timerReads;
std::vector<double> frameTimerReads;
size_t timerCursor = 0;
sejson::Mut recTimer = sejson::Mut::array();
std::vector<double> recTimerFrame;
std::string recUsername;
bool recUsernameSeen = false;
std::string replayUsername;
int passBase = 0;
std::vector<double> frameTimesMs;
std::vector<std::string> answers;
size_t nextAnswer = 0;

int frameIndex = 0;
bool started = false;
bool finished = false;
double scriptMs = 0, hashMs = 0;
double drawMsFrame = 0, drawMsTotal = 0; // time inside DrawScopes: this frame, and all frames
int drifted = 0;
Timer wallStart(false, true);
std::string finalHash = "unfinished";
std::vector<std::string> checkpoints;

SE_Mutex outputMutex;
bool mutexReady = false;
bool inFrame = false;
double scriptMsAtFrameStart = 0;
int framesDone = 0;

class Lock {
  public:
    Lock() {
        if (!mutexReady) {
            outputMutex.init();
            mutexReady = true;
        }
        outputMutex.lock();
    }
    ~Lock() { outputMutex.unlock(); }
    Lock(const Lock &) = delete;
    Lock &operator=(const Lock &) = delete;
};

std::set<std::string> heldKeys;
int wheelTicks = 0;
std::vector<std::string> keyEvents;
bool knowsKeyRepeats = true;

bool begun = false;
bool armed = false;
bool interactive = false;
bool realTime = false;
bool cli = false;
bool cliRealTime = false;
std::string pendingKey;
uint64_t seed = 1;
InputDevice *realDevice = nullptr;
bool pauseRequested = false;
int stepsRemaining = 0;
bool steppedPause = false;
constexpr double SPEEDS[] = {0.25, 0.5, 1, 2, 4, 8, 0};
size_t speedIndex = 2;
bool suppressHats = false;
struct InputSnapshot {
    Input::Mouse mouse{};
    std::unordered_map<std::string, int> keyHeld;
    std::vector<std::string> buffer;
    std::unordered_set<Block *> codePressed;
};
InputSnapshot paused;
bool restorePending = false;
Timer paceTimer(false, true);
Timer renderTimer(false, true);
Timer recordTimer(false, true);

constexpr int CHECKPOINT_FRAMES[] = {1, 2, 3, 5, 8, 13, 20, 30, 50, 80, 120, 200, 300, 500, 800};

std::string jsNumber(double n) {
    return Math::toString(n);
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

bool hashSkipCloud = false;

std::string commonFields(Sprite *s) {
    std::string out = std::to_string(s->currentCostume);
    const double effects[] = {s->colorEffect, s->fisheyeEffect, s->whirlEffect, s->pixelateEffect, s->mosaicEffect, s->brightnessEffect, s->ghostEffect};
    for (double e : effects)
        out += "\x1f" + roundedNumber(e);

    std::vector<std::string> vars, lists;
    for (auto &[id, var] : s->variables) {
        if (hashSkipCloud && var.name.compare(0, 3, "\xE2\x98\x81") == 0) continue;
        vars.push_back(var.name + "=" + valueText(BlockExecutor::getVariableValueAs<Value>(&var)));
    }
    for (auto &[id, list] : s->lists) {
        std::string text = list.name + "#" + std::to_string(list.items.size()) + "#";
        const size_t length = list.items.size();
        bool first = true;
        if (length > 10000) {
            for (size_t i = 0; i < 1000; i++) {
                const size_t index = static_cast<size_t>(std::floor(static_cast<double>(i) * (static_cast<double>(length) / 1000.0)));
                if (!first) text += "\x1e";
                first = false;
                text += valueText(list.items.get(index));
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

    for (size_t i = text.find('\xED'); i != std::string::npos && i + 2 < text.size(); i = text.find('\xED', i + 1)) {
        if ((text[i + 1] & 0xE0) == 0xA0) text.replace(i, 3, "\xEF\xBF\xBD");
    }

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

std::vector<std::string> stageSummary() {
    std::vector<std::string> out;
    if (!Scratch::stageSprite) return out;
    for (auto &[id, var] : Scratch::stageSprite->variables) {
        if (var.name.compare(0, 3, "\xE2\x98\x81") == 0) continue;
        out.push_back(var.name + "=" + valueText(BlockExecutor::getVariableValueAs<Value>(&var)));
    }
    std::sort(out.begin(), out.end());
    return out;
}

struct Check {
    int frame;
    std::string hash;
    std::vector<std::string> stage;
};
std::vector<Check> checks;
size_t nextCheck = 0;
int divergedAt = -1;
constexpr int CHECK_INTERVAL = 15;

Check takeCheck(int frame) {
    hashSkipCloud = true;
    Check check{frame, stateHash(), stageSummary()};
    hashSkipCloud = false;
    return check;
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
    printf("[PROJECT] %s | %s | %s | %s | %d/%d | %d | %s | %s\n", replayId.c_str(), num(scriptMs).c_str(), num(drawMsTotal).c_str(), num(frameMs).c_str(), frames, totalFrames, drifted, hash.c_str(), checks.c_str());
    printf("[PROJECT] DONE\n");
    std::fflush(stdout);
}

void fail(const std::string &message) {
    Lock lock;
    if (finished) return;
    finished = true;
    printf("[PROJECT] %s | error | %s\n[PROJECT] DONE\n", replayId.c_str(), message.c_str());
    std::fflush(stdout);
}

void watchdog() {
    for (;;) {
        SE_Thread::sleep(100);
        Lock lock;
        if (finished) return;
        if (!started || !inFrame) continue;
        if (wallStart.getTimeMsDouble() < budgetMs + 3000) continue;
        finished = true;
        const int reached = framesDone;
        scriptMs = scriptMsAtFrameStart;
        const std::string bound = std::to_string(reached + 1) + ":" + num(scriptMs + 3000);
        emitResult("unfinished", reached, bound, scriptMs);
        std::_Exit(0);
    }
}

void finishReplay() {
    Lock lock;
    if (finished) return;
    finished = true;
    if (!cli) return;
    const double frameMs = wallStart.getTimeMsDouble() - hashMs;
    emitResult(finalHash, frameIndex, "", frameMs);
}

bool inGameplay() {
#ifdef ENABLE_MENU
    return MenuManager::currentMenu == MenuId::Ingame;
#else
    return true;
#endif
}

class ReplayInput : public InputDevice {
  public:
    explicit ReplayInput(InputDevice *real) : real(real) {
        if (real) setControllerType(real->getControllerType());
    }

    std::array<int, 2> getTouchPosition() override { return passthrough() ? real->getTouchPosition() : std::array<int, 2>{0, 0}; }
    std::vector<InputTouch> getTouches() override { return passthrough() ? real->getTouches() : std::vector<InputTouch>{}; }
    bool hasConnectedGamepad() override { return real && real->hasConnectedGamepad(); }
    void setClipboardText(const std::string &text) override {
        if (real) real->setClipboardText(text);
    }
    bool getClipboardText(std::string &out) override { return real && real->getClipboardText(out); }
    void startTextInput(const std::string &hintText, bool numberKeyboard) override {
        if (real) real->startTextInput(hintText, numberKeyboard);
        else InputDevice::startTextInput(hintText, numberKeyboard);
    }
    bool isTextInputActive() override { return real ? real->isTextInputActive() : InputDevice::isTextInputActive(); }
    void endTextInput() override {
        if (real) real->endTextInput();
        else InputDevice::endTextInput();
    }

    void getInput() override {
        if (passthrough()) {
            real->getInput();
            escapeDown = holdingEscape();
            return;
        }
        if (real) {
            const Input::Mouse mouse = Input::mousePointer;
            suppressHats = true;
            real->getInput();
            suppressHats = false;
            const bool escape = holdingEscape();
            if (escape && !escapeDown) pauseRequested = true;
            escapeDown = escape;
            if (std::find(Input::inputKeys.begin(), Input::inputKeys.end(), "1") != Input::inputKeys.end()) {
                if (!holdingStart) {
                    holdTimer.start();
                    holdingStart = true;
                }
                if (holdTimer.hasElapsed(3000)) {
                    pauseRequested = true;
                    holdingStart = false;
                }
            } else {
                holdingStart = false;
            }
            Input::mousePointer = mouse;
            Input::mouseScrollPrecise = 0;
            Input::leftJoystick = {0, 0};
            Input::rightJoystick = {0, 0};
        }

        Input::inputKeys.clear();
        Input::inputButtons.clear();
        for (const auto &k : heldKeys)
            Input::inputKeys.push_back(k);
        Input::mouseScrollDelta = wheelTicks;
        wheelTicks = 0;
        if (std::any_of(Input::inputKeys.begin(), Input::inputKeys.end(), isScratchKey)) Input::inputKeys.push_back("any");
        if (knowsKeyRepeats) Input::keyEvents = &keyEvents;
        BlockExecutor::executeKeyHats();
        Input::keyEvents = nullptr;
        keyEvents.clear();
        BlockExecutor::doSpriteClicking();
    }

    std::string openSoftwareKeyboard(const char *hint) override {
        if (nextAnswer < answers.size()) return answers[nextAnswer++];
        if (passthrough()) return real->openSoftwareKeyboard(hint);
        return "";
    }

  private:
    InputDevice *real;
    bool escapeDown = false;
    bool holdingStart = false;
    Timer holdTimer{false, true};

    bool passthrough() const { return real && !inGameplay(); }
    static bool holdingEscape() {
        return std::find(Input::inputKeys.begin(), Input::inputKeys.end(), "escape") != Input::inputKeys.end();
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
        if (e.value("down", false)) {
            heldKeys.insert(name);
            keyEvents.push_back(name);
            if (isScratchKey(name)) keyEvents.push_back("any");
        } else {
            heldKeys.erase(name);
        }
    } else if (type == "mouse") {
        if (e.contains("x") || e.contains("y")) Input::mousePointer.isUnplaced = false;
        if (e.contains("x")) {
            const double width = Scratch::projectWidth;
            Input::mousePointer.x = width * ((e["x"].get<double>() + width / 2) / width - 0.5);
        }
        if (e.contains("y")) {
            const double height = Scratch::projectHeight;
            Input::mousePointer.y = -height * ((height / 2 - e["y"].get<double>()) / height - 0.5);
        }
        Input::clampMouseToStage();
        Input::mousePointer.isMoving = true;
        if (e.contains("down")) {
            Input::mousePointer.isPressed = e["down"].get<bool>();
            if (!Input::mousePointer.isPressed) Input::mousePointer.heldFrames = 0;
            const int button = e.value("button", 0);
            Input::mousePointer.mouseButton = button == 2 ? Input::Mouse::RIGHT : button == 1 ? Input::Mouse::MIDDLE
                                                                                              : Input::Mouse::LEFT;
            if (Input::mousePointer.isPressed && Input::mousePointer.heldFrames == 0) BlockExecutor::doSpriteClicking();
        }
    } else if (type == "answer") {
        if (Input::isTextInputActive()) {
            Input::inputText = e.value("text", "");
            Input::endTextInput();
        }
    } else if (type == "wheel") {
        const double dy = e.value("dy", 0.0);
        if (dy != 0) wheelTicks = dy < 0 ? 1 : -1;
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
sejson::Mut recChecks = sejson::Mut::array();
std::vector<int> recPasses;
int recFrame = 0;
int recPassCount = 0;
struct ClockRead {
    int pass;
    int index;
    double ms;
};
bool clockWindow = false;
int clockPass = 0;
int clockIndex = 0;
int64_t clockBase = 0;
std::vector<ClockRead> frameReads;
size_t readCursor = 0;
double readMs = 0;
bool haveReads = false;
std::unordered_map<int, std::vector<ClockRead>> allReads;
sejson::Mut recReads = sejson::Mut::array();
std::vector<ClockRead> recReadFrame;
int recReadPass = -1;
int recReadIndex = 0;
double recReadLast = -1;

std::set<std::string> recKeys;
double recMouseX = 0, recMouseY = 0;
bool recMouseDown = false, recMouseInit = false;
bool recWritten = false;
bool recTurbo = false;
std::vector<double> recTimes;
double recFrameTime = -1;
constexpr double EPOCH_2025_01_01_12 = 1735732800000.0;
std::vector<int> recUnpolled;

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
    out["seed"] = seed;
    out["checks"] = recChecks;
    out["reads"] = recReads;
    out["keyRepeats"] = true;
    if (recUsernameSeen) out["username"] = recUsername;
    out["timer"] = recTimer;
    sejson::Mut unpolled = out["unpolled"].set_array();
    for (const int frame : recUnpolled)
        unpolled.push_back(frame);
    sejson::Mut times = out["times"].set_array();
    for (const double ms : recTimes)
        times.push_back(ms);
    std::ofstream file(recordFile);
    file << out.dump();
}

void resetState() {
    replayActive = recordActive = false;
    replayFile.clear();
    recordFile.clear();
    replayId = "1";
    budgetMs = 10000;
    framerate = 30;
    totalFrames = 0;
    passesPerFrame.clear();
    events.clear();
    replayDoc = sejson::Doc();
    nextEvent = 0;
    answers.clear();
    nextAnswer = 0;
    frameIndex = 0;
    started = false;
    finished = false;
    scriptMs = hashMs = 0;
    drawMsFrame = drawMsTotal = 0;
    drifted = 0;
    finalHash = "unfinished";
    checkpoints.clear();
    heldKeys.clear();
    keyEvents.clear();
    wheelTicks = 0;
    begun = interactive = realTime = false;
    pendingKey.clear();
    pauseRequested = suppressHats = false;
    restorePending = false;
    stepsRemaining = 0;
    steppedPause = false;
    speedIndex = 2;
    seed = 1;
    recEvents = sejson::Mut::array();
    recChecks = sejson::Mut::array();
    checks.clear();
    nextCheck = 0;
    divergedAt = -1;
    recPasses.clear();
    recFrame = recPassCount = 0;
    recKeys.clear();
    recMouseX = recMouseY = 0;
    recMouseDown = recMouseInit = false;
    recWritten = false;
    recTurbo = false;
    recTimes.clear();
    recFrameTime = -1;
    recUnpolled.clear();
    recReads = sejson::Mut::array();
    recUsername.clear();
    recUsernameSeen = false;
    replayUsername.clear();
    recReadFrame.clear();
    allReads.clear();
    frameReads.clear();
    haveReads = false;
    clockWindow = false;
    Timer::clockSource = nullptr;
    recTimer = sejson::Mut::array();
    recTimerFrame.clear();
    timerReads.clear();
    frameTimerReads.clear();
    timerCursor = 0;
    passBase = 0;
    unpolledFrames.clear();
    frameTimesMs.clear();
    {
        Lock lock;
        inFrame = false;
        scriptMsAtFrameStart = 0;
        framesDone = 0;
    }
}

int64_t clockForMs(double ms) {
    return 1000000000000LL + std::llround(ms * 1000000.0);
}

int64_t clockSourceFn() {
    if (recordActive) {
        const double ms = recordTimer.getTimeMsDouble();
        if (!clockWindow) return clockForMs(ms);
        const double q = std::floor(ms * 200.0) / 200.0;
        if (recPassCount != recReadPass) {
            recReadPass = recPassCount;
            recReadIndex = 0;
        }
        const int index = recReadIndex++;
        if (q != recReadLast) {
            recReadLast = q;
            recReadFrame.push_back({recReadPass, index, q});
        }
        return clockForMs(q);
    }
    if (!clockWindow || !haveReads) return clockBase;
    if (clockPass != recReadPass) {
        recReadPass = clockPass;
        clockIndex = 0;
    }
    const int index = clockIndex++;
    while (readCursor < frameReads.size() && (frameReads[readCursor].pass < clockPass || (frameReads[readCursor].pass == clockPass && frameReads[readCursor].index <= index)))
        readMs = frameReads[readCursor++].ms;
    return clockForMs(readMs);
}

void setClockBase(int64_t ns) {
    clockBase = ns;
    Timer::setVirtualClock(ns);
}

std::string recordingsRoot() {
    return OS::getConfigFolderLocation() + "Replays/";
}

double paceFramerate() {
    return framerate >= 120 ? 60 : std::max(framerate, 1.0);
}

void renderFrame(ScriptThread &monitorThread) {
    BlockExecutor::updateMonitors(&monitorThread);
    if (SpeechManager *speech = Render::getSpeechManager()) speech->update();
    Render::renderSprites();
#ifdef ENABLE_MENU
    MenuManager::builder.dirty = true;
#endif
    Scratch::flushCostumeImages();
    Mixer::drainRetiredStreams();
}

std::string formatTime(double seconds) {
    const int total = static_cast<int>(seconds);
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%d:%02d", total / 60, total % 60);
    return buffer;
}

void announceFinished() {
    Mixer::setAllStreamsPaused(true);
#ifdef ENABLE_MENU
    UI::Theme::loadMenuFonts();
    MenuManager::unloadMenu(MenuId::PopupMenu);
    const std::string text = TranslationManager::getTranslation("ui.replay.finished") + " (" + std::to_string(frameIndex) + " / " + formatTime(frameIndex / framerate) + ")";
    MenuManager::loadedMenus[MenuId::PopupMenu] = std::make_unique<PopupMenu>(PopupType::Acknowledgement, text);
    MenuManager::changeMenu(MenuId::PopupMenu);
    PopupMenu *popup = static_cast<PopupMenu *>(MenuManager::loadedMenus[MenuId::PopupMenu].get());
    while (Render::appShouldRun() && popup->accepted == -1) {
        Render::beginFrame(1, 0, 0, 0);
        Input::getInput();
        MenuManager::render();
        Render::endFrame();
    }
    MenuManager::toUnload = MenuId::PopupMenu;
#endif
}

} // namespace

namespace Replay {

static int drawDepth = 0;

DrawScope::DrawScope() {
    counted = replayActive && inFrame;
    active = counted && drawDepth == 0;
    if (counted) drawDepth++;
    if (active) timer.start();
}

DrawScope::~DrawScope() {
    if (counted) drawDepth--;
    if (!active) return;
    drawMsFrame += timer.getTimeMsDouble();
}

void onFastPass(uint64_t taken) {
    clockPass = passBase + static_cast<int>(taken);
}

bool replaying() { return replayActive; }
bool replayingBaseRecording() { return replayActive && frameTimesMs.empty(); }
bool recording() { return recordActive; }
bool soundOff() {
    if (!replayActive) return false;
    if (!interactive || !realTime) return true;
    return !Mixer::audioEnabled && frameTimesMs.empty();
}
bool suppressingRealInput() { return suppressHats; }

void configure(const std::string &file, const std::string &id, double budget, const std::string &record) {
    replayFile = file;
    replayActive = !file.empty();
    cli = replayActive;
    if (!id.empty()) replayId = id;
    if (budget > 0) budgetMs = budget;
    recordFile = record;
    recordActive = !record.empty() && !replayActive;
}

void setCliRealTime(bool value) { cliRealTime = value; }

void armRecording(bool value) { armed = value; }
bool recordingArmed() { return armed; }

void startReplay(const std::string &file, const std::string &projectPath, bool real) {
    resetState();
    replayFile = file;
    replayActive = true;
    interactive = true;
    realTime = real;
    pendingKey = projectKey(projectPath);
    budgetMs = 0;
}

void cancelPending() {
    if (!begun) resetState();
}

std::string projectKey(const std::string &projectPath) {
    std::string name = projectPath;
    while (!name.empty() && (name.back() == '/' || name.back() == '\\'))
        name.pop_back();
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string::npos) name.erase(0, slash + 1);
    const size_t dot = name.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        std::string ext = name.substr(dot);
        std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
        if (ext == ".sb3" || ext == ".sb2" || ext == ".sb") name.erase(dot);
    }
    for (char &c : name)
        if (c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') c = '_';
    return name;
}

static std::string newRecordingPath(const std::string &projectPath) {
    const std::string folder = recordingsRoot() + projectKey(projectPath) + "/";
    if (!FileSystem::createDirectory(folder).has_value()) return "";
    char stamp[32];
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02d_%02d-%02d-%02d", TimeSE::getYear(), TimeSE::getMonth(), TimeSE::getDay(), TimeSE::getHours(), TimeSE::getMinutes(), TimeSE::getSeconds());
    return folder + stamp + ".json";
}

static bool readRecording(const std::string &path, Recording &out) {
    std::ifstream file(path);
    if (!file) return false;
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    const sejson::Doc doc = sejson::Doc::parse(text);
    const sejson::Value rec = doc.root();
    if (!rec.is_object() || !rec["passes"].is_array() || !rec["inputs"].is_array()) return false;
    out.frames = rec.value("frames", 0);
    out.framerate = rec.value("framerate", 30.0);
    return out.frames > 0;
}

std::vector<Recording> listRecordings(const std::string &projectPath) {
    std::vector<Recording> out;
    const std::string folder = recordingsRoot() + projectKey(projectPath) + "/";
    const auto names = FileSystem::listDirectory(folder);
    if (!names.has_value()) return out;
    for (const std::string &fileName : names.value()) {
        if (fileName.size() <= 5 || fileName.compare(fileName.size() - 5, 5, ".json") != 0) continue;
        Recording rec;
        rec.path = folder + fileName;
        rec.name = fileName.substr(0, fileName.size() - 5);
        if (rec.name.size() == 19 && rec.name[4] == '-' && rec.name[10] == '_' && rec.name[13] == '-') {
            rec.name[10] = ' ';
            for (const size_t i : {13, 16})
                rec.name[i] = ':';
        }
        rec.valid = readRecording(rec.path, rec);
        rec.modified = FileSystem::fileModifiedTime(rec.path);
        out.push_back(std::move(rec));
    }
    std::sort(out.begin(), out.end(), [](const Recording &a, const Recording &b) { return a.modified != b.modified ? a.modified > b.modified : a.name > b.name; });
    return out;
}

std::string renameRecording(const std::string &path, const std::string &newName) {
    const std::string name = Unzip::sanitizeGroupName(newName);
    if (name.empty()) return "";
    const std::string folder = FileSystem::parentPath(path) + "/";
    std::string target = folder + name + ".json";
    if (target == path) return path;
    for (int n = 2; FileSystem::fileExists(target); n++)
        target = folder + name + " (" + std::to_string(n) + ").json";
    FileSystem::renameFile(path, target);
    return FileSystem::fileExists(target) ? target : "";
}

bool deleteRecording(const std::string &path) {
    FileSystem::removeFile(path);
    return !FileSystem::fileExists(path);
}

void stepFrames(int count) {
    if (replayActive && interactive && count > 0) stepsRemaining = count;
}

static void applyAudioSpeed() {
    Mixer::setPlaybackSpeed(interactive && realTime ? static_cast<float>(SPEEDS[speedIndex]) : 0.0f);
}

void changeSpeed(int direction) {
    constexpr int last = static_cast<int>(sizeof(SPEEDS) / sizeof(SPEEDS[0])) - 1;
    speedIndex = static_cast<size_t>(std::clamp(static_cast<int>(speedIndex) + direction, 0, last));
    applyAudioSpeed();
}

bool consumeStepPause() {
    const bool was = steppedPause;
    steppedPause = false;
    return was;
}

Status status() {
    Status out;
    if (!begun) return out;
    if (replayActive) {
        out.mode = Status::Mode::Replaying;
        out.frame = frameIndex;
        out.totalFrames = totalFrames;
        out.seconds = frameIndex / framerate;
        out.totalSeconds = totalFrames / framerate;
        out.divergedAt = divergedAt;
        out.realTime = interactive && realTime;
        out.speed = SPEEDS[speedIndex];
    } else if (recordActive) {
        out.mode = Status::Mode::Recording;
        out.frame = recFrame;
        out.seconds = recordTimer.getTimeMsDouble() / 1000.0;
    }
    return out;
}

static void abandon() {
    const bool wasCli = cli;
    resetState();
    if (wasCli) OS::toExit = true;
}

bool begin() {
    if (begun) return true;
    if (!pendingKey.empty() && pendingKey != projectKey(Unzip::filePath)) resetState();

    if (!replayActive && !recordActive && armed) {
        const std::string path = newRecordingPath(Unzip::filePath);
        if (path.empty()) {
            Log::logWarning("Could not create a folder for the replay recording.");
        } else {
            recordFile = path;
            recordActive = true;
            interactive = true;
        }
    }
    armed = false;
    if (!replayActive && !recordActive) return true;
    if (cli && cliRealTime) interactive = realTime = true;

    begun = true;
    if (recordActive) {
        seed = static_cast<uint64_t>(rand() % 0x7fffffff) + 1;
        srand(static_cast<unsigned>(seed));
        fastRandomSeed(seed);
        fastRandomSeedSfc32(static_cast<uint32_t>(seed));
        recordTimer.start();
        Timer::clockSource = clockSourceFn;
        {
            sejson::Mut e = recEvents.push_object();
            e["type"] = "greenFlag";
            e["frame"] = 0;
        }
        static bool hooked = false;
        if (!hooked) {
            hooked = true;
            std::atexit([] { finishRecording(); });
        }
        return true;
    }

    std::ifstream file(replayFile);
    if (!file) {
        fail("cannot open " + replayFile);
        abandon();
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    replayDoc = sejson::Doc::parse(text);
    const sejson::Value rec = replayDoc.root();
    if (!rec.is_object() || !rec["passes"].is_array() || !rec["inputs"].is_array()) {
        fail("bad recording: expected an object with \"passes\" and \"inputs\" arrays");
        abandon();
        return false;
    }
    framerate = rec.value("framerate", 30.0);
    totalFrames = rec.value("frames", 0);
    seed = static_cast<uint64_t>(rec.value("seed", 1.0));
    for (const sejson::Value pass : rec["passes"])
        passesPerFrame.push_back(pass.get<int>());
    if (rec["times"].is_array())
        for (const sejson::Value time : rec["times"])
            frameTimesMs.push_back(time.get<double>());
    if (frameTimesMs.size() != passesPerFrame.size()) frameTimesMs.clear();
    if (rec["unpolled"].is_array())
        for (const sejson::Value frame : rec["unpolled"])
            unpolledFrames.insert(frame.get<int>());
    else if (!frameTimesMs.empty() && framerate <= 120) {
        const double period = 1000.0 / framerate;
        double lastPoll = -1e9;
        for (size_t i = 0; i < frameTimesMs.size(); i++) {
            if (frameTimesMs[i] - lastPoll >= period * 0.9) lastPoll = frameTimesMs[i];
            else unpolledFrames.insert(static_cast<int>(i));
        }
    }
    replayUsername = rec.value("username", std::string());
    knowsKeyRepeats = !rec["reads"].is_array() || rec["keyRepeats"].get<bool>();
    if (rec["reads"].is_array()) {
        haveReads = true;
        for (const sejson::Value entry : rec["reads"]) {
            if (!entry.is_array() || entry.size() < 2) continue;
            std::vector<ClockRead> &reads = allReads[entry[0].get<int>()];
            const std::string text = entry[1].get<std::string>();
            const char *c = text.c_str();
            char *end = nullptr;
            long long units = 0;
            while (*c) {
                const long pass = std::strtol(c, &end, 10);
                if (end == c) break;
                const long index = std::strtol(end, &end, 10);
                units += std::strtoll(end, &end, 10);
                c = end;
                reads.push_back({static_cast<int>(pass), static_cast<int>(index), static_cast<double>(units) / 200.0});
            }
        }
    }
    if (rec["timer"].is_array()) {
        for (const sejson::Value entry : rec["timer"]) {
            if (!entry.is_array() || entry.size() < 2) continue;
            std::vector<double> &reads = timerReads[entry[0].get<int>()];
            for (size_t i = 1; i < entry.size(); i++)
                reads.push_back(entry[i].get<double>());
        }
    }
    if (rec["checks"].is_array()) {
        for (const sejson::Value entry : rec["checks"]) {
            Check check{entry.value("frame", 0), entry.value("hash", ""), {}};
            if (entry["stage"].is_array())
                for (const sejson::Value line : entry["stage"])
                    check.stage.push_back(line.get<std::string>());
            checks.push_back(std::move(check));
        }
    }
    for (const sejson::Value input : rec["inputs"]) {
        events.push_back({input.value("frame", 0), input});
        if (input.value("type", "") == "answer") answers.push_back(input.value("text", ""));
    }
    std::stable_sort(events.begin(), events.end(), [](const Event &a, const Event &b) { return a.frame < b.frame; });

    realDevice = Input::getGlobalInputDevice();
    if (!interactive) {
        Input::destroyGlobalInputDevice();
        realDevice = nullptr;
    }
    Input::setGlobalInputDevice(new ReplayInput(realDevice));
    Input::mousePointer.x = 0;
    Input::mousePointer.y = 0;
    Input::mousePointer.isPressed = false;
    Input::mousePointer.isUnplaced = true;
    Input::mousePointer.isMoving = true;
    Input::mousePointer.heldFrames = 0;

    srand(static_cast<unsigned>(seed));
    fastRandomSeed(seed);
    fastRandomSeedSfc32(static_cast<uint32_t>(seed));
    paceTimer.start();
    renderTimer.start();
    if (interactive) applyAudioSpeed();
    if (!interactive) {
        static SE_Thread watchdogThread;
        if (watchdogThread.create([](void *) { watchdog(); }, nullptr, 64 * 1024, 1, -2, "replay watchdog")) watchdogThread.detach();
    }
    return true;
}

void end() {
    if (!begun) return;
    finishRecording();
    if (replayActive) {
        Mixer::setPlaybackSpeed(1.0f);
        if (interactive) {
            delete Input::getGlobalInputDevice();
            Input::setGlobalInputDevice(realDevice);
        }
        realDevice = nullptr;
        Timer::clockSource = nullptr;
        Timer::setVirtualClock(-1);
        TimeSE::setVirtualUnixMs(-1);
    }
    resetState();
}

std::pair<bool, bool> stepFrame(ScriptThread &monitorThread) {
    if (finished) {
        OS::toExit = true;
        return {false, false};
    }
    if (!started) {
        started = true;
        wallStart.start();
        paceTimer.start();
    }

    if (interactive) {
        if (Scratch::shouldStop) {
            Scratch::shouldStop = false;
            return {false, true};
        }
#ifdef ENABLE_MENU
        if (pauseRequested) {
            pauseRequested = false;
            steppedPause = stepsRemaining == -1;
            stepsRemaining = 0;
            paused = {Input::mousePointer, Input::keyHeldDuration, Input::inputBuffer, Input::codePressedBlockOpcodes};
            restorePending = true;
            Input::keyHeldDuration["escape"] = 1;
            Timer::clockSource = nullptr;
            Timer::setVirtualClock(-1);
            MenuManager::changeMenu(MenuId::PauseMenu);
            UI::Theme::loadMenuFonts();
            return {true, false};
        }
#endif
    }

    if (restorePending) {
        restorePending = false;
        Input::mousePointer = paused.mouse;
        Input::keyHeldDuration = std::move(paused.keyHeld);
        Input::inputBuffer = std::move(paused.buffer);
        Input::codePressedBlockOpcodes = std::move(paused.codePressed);
    }

    const bool outOfFrames = frameIndex >= totalFrames;
    const bool outOfBudget = !interactive && frameIndex > 0 && wallStart.getTimeMsDouble() >= budgetMs;
    if (outOfFrames || outOfBudget) {
        finishReplay();
        if (interactive && !cli) {
            announceFinished();
            return {false, true};
        }
        OS::toExit = true;
        return {false, false};
    }

    if (interactive && realTime && SPEEDS[speedIndex] > 0) {
        const double period = 1000.0 / (paceFramerate() * SPEEDS[speedIndex]);
        for (double left = period - paceTimer.getTimeMsDouble(); left > 0; left = period - paceTimer.getTimeMsDouble())
            if (left > 2.0) SE_Thread::sleep(1);
        paceTimer.start();
    }

    const int f = frameIndex;
    const double frameMs = f < static_cast<int>(frameTimesMs.size()) ? frameTimesMs[f] : static_cast<double>(f) * 1000.0 / framerate;
    setClockBase(clockForMs(frameMs));
    Timer::clockSource = clockSourceFn;
    frameReads.clear();
    if (const auto reads = allReads.find(f); reads != allReads.end()) frameReads = std::move(reads->second);
    readCursor = 0;
    readMs = frameMs;
    recReadPass = -1;
    clockPass = 0;
    clockWindow = false;
    frameTimerReads.clear();
    if (const auto reads = timerReads.find(f); reads != timerReads.end()) frameTimerReads = std::move(reads->second);
    timerCursor = 0;
    passBase = 0;
    TimeSE::setVirtualUnixMs(EPOCH_2025_01_01_12 + frameMs);

    {
        Lock lock;
        scriptMsAtFrameStart = scriptMs;
        inFrame = true;
    }
    Timer frameTimer(true, true);
    if (interactive) Overlay::beginFrame();

    if (f == 0) BlockExecutor::tickFrameClock();
    while (nextEvent < events.size() && events[nextEvent].frame <= f)
        applyEvent(events[nextEvent++].data);
    if (!unpolledFrames.count(f)) {
        Input::getInput();
        BlockExecutor::startFrame();
        BlockExecutor::executeEdgeHats();
        BlockExecutor::tickFrameClock();
    }

    const int wanted = f < static_cast<int>(passesPerFrame.size()) ? passesPerFrame[f] : 1;
    int ran = 0;
    for (; ran < wanted; ran++) {
        if (BlockExecutor::threads.empty() && BytecodeExecutor::threads.empty()) break;
        if (interactive && frameTimer.getTimeMsDouble() > 250.0) break;
        passBase = ran;
        clockPass = ran;
        clockWindow = true;
        BytecodeExecutor::fastPassesLeft = wanted - ran - 1;
        BytecodeExecutor::fastPassesTaken = 0;
        BlockExecutor::runThreads();
        BytecodeExecutor::runThreads();
        ran += static_cast<int>(BytecodeExecutor::fastPassesTaken);
        if (Scratch::shouldStop) break;
        if (BytecodeExecutor::passIdle) {
            ran = wanted;
            break;
        }
    }
    BytecodeExecutor::fastPassesLeft = -1;
    clockWindow = false;
    BlockExecutor::cleanupSprites();
    if (interactive) {
        Overlay::endScripts();
        Overlay::setPasses(ran);
    }
    if (ran != wanted) drifted++;

    {
        const double frameElapsed = frameTimer.getTimeMsDouble();
        const double drawThisFrame = std::min(drawMsFrame, frameElapsed);
        scriptMs += frameElapsed - drawThisFrame;
        drawMsTotal += drawThisFrame;
        drawMsFrame = 0;
    }
    frameIndex++;
    {
        Lock lock;
        inFrame = false;
        framesDone = frameIndex;
    }

    if (nextCheck < checks.size() && checks[nextCheck].frame == frameIndex) {
        const Check &expected = checks[nextCheck++];
        if (divergedAt < 0) {
            const Check actual = takeCheck(frameIndex);
            if (actual.hash != expected.hash) {
                divergedAt = frameIndex;
                Log::logWarning("Replay is out of sync with the recording at frame " + std::to_string(frameIndex) + ".");
                int shown = 0;
                for (const std::string &line : expected.stage) {
                    if (std::find(actual.stage.begin(), actual.stage.end(), line) != actual.stage.end()) continue;
                    const std::string name = line.substr(0, line.find('='));
                    std::string now = "(missing)";
                    for (const std::string &candidate : actual.stage)
                        if (candidate.compare(0, name.size() + 1, name + "=") == 0) now = candidate.substr(name.size() + 1);
                    Log::logWarning("  " + name + ": recorded " + line.substr(name.size() + 1) + ", replay " + now);
                    if (++shown == 8) break;
                }
            }
        }
    }
    while (nextCheck < checks.size() && checks[nextCheck].frame < frameIndex)
        nextCheck++;

    const bool last = frameIndex == totalFrames;
    const bool atCheckpoint = last || std::find(std::begin(CHECKPOINT_FRAMES), std::end(CHECKPOINT_FRAMES), frameIndex) != std::end(CHECKPOINT_FRAMES);
    if (atCheckpoint && !interactive) {
        Timer hashTimer(true, true);
        const std::string hash = stateHash();
        hashMs += hashTimer.getTimeMsDouble();
        Lock lock;
        checkpoints.push_back(std::to_string(frameIndex) + ":" + num(scriptMs) + ":" + hash);
        finalHash = hash;
    }

    const bool stepping = stepsRemaining != 0;
    const bool everyFrame = realTime && SPEEDS[speedIndex] > 0 && SPEEDS[speedIndex] <= 2;
    if (interactive && (stepping || everyFrame || renderTimer.getTimeMsDouble() >= 100.0)) {
        renderTimer.start();
        Overlay::beginRender();
        renderFrame(monitorThread);
        Overlay::endRender();
    }

    if (stepsRemaining > 0 && --stepsRemaining == 0) {
        stepsRemaining = -1;
        pauseRequested = true;
    }

    if (Scratch::shouldStop) {
        if (interactive) {
            Scratch::shouldStop = false;
            return {false, true};
        }
        finishReplay();
        OS::toExit = true;
        return {false, false};
    }
    return {true, false};
}

static double recordTime() { return std::floor(recordTimer.getTimeMsDouble() * 100) / 100; }

double recordFrameClock() {
    if (recFrame > 0 || recFrameTime < 0) recFrameTime = recordTime();
    return EPOCH_2025_01_01_12 + recFrameTime;
}

void recordFrameInputs(bool polled) {
    if (!recordActive) return;
    recTimes.push_back(polled || recFrame == 0 ? recFrameTime : recordTime());
    clockWindow = true;
    recReadPass = -1;
    recReadLast = -1;
    recReadFrame.clear();
    if (!polled) recUnpolled.push_back(recFrame);
    std::set<std::string> now;
    for (const auto &k : Input::inputKeys)
        if (k != "any") now.insert(k);
    for (const auto &k : now) {
        if (recKeys.count(k) && !Input::keyPressedOrRepeated(k)) continue;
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

    if (Scratch::turbo != recTurbo) {
        recTurbo = Scratch::turbo;
        sejson::Mut e = recEvents.push_object();
        e["type"] = "turbo";
        e["frame"] = recFrame;
        e["on"] = recTurbo;
    }

    const double x = Input::mousePointer.x, y = Input::mousePointer.y;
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
    if (!recordActive) return;
    recPassCount++;
}

std::string username(const std::string &actual) {
    if (recordActive) {
        recUsername = actual;
        recUsernameSeen = true;
        return actual;
    }
    return replayActive ? replayUsername : actual;
}

double timerReading(double value) {
    if (recordActive) {
        recTimerFrame.push_back(value);
    } else if (replayActive && timerCursor < frameTimerReads.size()) {
        return frameTimerReads[timerCursor++];
    }
    return value;
}

void recordFrameEnd() {
    if (!recordActive) return;
    clockWindow = false;
    if (!recReadFrame.empty()) {
        std::string text;
        long long previous = 0;
        for (const ClockRead &r : recReadFrame) {
            const long long units = std::llround(r.ms * 200.0);
            text += std::to_string(r.pass) + " " + std::to_string(r.index) + " " + std::to_string(units - previous) + " ";
            previous = units;
        }
        sejson::Mut entry = recReads.push_array();
        entry.push_back(recFrame);
        entry.push_back(text);
        recReadFrame.clear();
    }
    if (!recTimerFrame.empty()) {
        sejson::Mut entry = recTimer.push_array();
        entry.push_back(recFrame);
        for (const double v : recTimerFrame)
            entry.push_back(v);
        recTimerFrame.clear();
    }
    recPasses.push_back(recPassCount);
    recFrame++;
    if (recFrame % CHECK_INTERVAL == 0) {
        const Check check = takeCheck(recFrame);
        sejson::Mut entry = recChecks.push_object();
        entry["frame"] = check.frame;
        entry["hash"] = check.hash;
        sejson::Mut stage = entry["stage"].set_array();
        for (const std::string &line : check.stage)
            stage.push_back(line);
    }
    if (recFrame % 300 == 0) writeRecording();
}

void recordControl(const std::string &type) {
    if (!recordActive || !begun) return;
    sejson::Mut e = recEvents.push_object();
    e["type"] = type;
    e["frame"] = recFrame;
}

void recordAnswer(const std::string &text) {
    if (!recordActive || !begun) return;
    sejson::Mut e = recEvents.push_object();
    e["type"] = "answer";
    e["frame"] = recFrame;
    e["text"] = text;
}

void finishRecording() {
    if (!recordActive || recWritten) return;
    recWritten = true;
    writeRecording();
}

} // namespace Replay
