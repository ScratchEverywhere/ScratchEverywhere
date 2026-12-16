#include "inspector.hpp"
#ifdef ENABLE_INSPECTOR

#include <algorithm>
#include <atomic>
#include <blockExecutor.hpp>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <bytecode_disassembler.hpp>
#include <collision.hpp>
#include <cstdio>
#include <input.hpp>
#include <iostream>
#include <map>
#include <os.hpp>
#include <queue>
#include <renderer.hpp>
#include <replxx.hxx>
#include <runtime.hpp>
#include <set>
#include <speech_manager.hpp>
#include <sstream>
#include <string>
#include <thread.hpp>
#include <types.hpp>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace Inspector {

bool paused = false;
bool active = false;
int stepsRemaining = 0;

struct WatchEntry {
    std::string targetStr;
    std::string lastValue; // as text, so type changes (5 -> "5") don't count as changes
    bool seen = false;     // false while the variable can't be resolved
};
static std::vector<WatchEntry> watchedVars;

// ---------------------------------------------------------------------------
// Command table. Dispatch is still the if/else chain in processCommands(); the
// table drives Tab completion, hints and highlighting.
// ---------------------------------------------------------------------------

enum class Arg { Command, Sprite, Var, Prop, Free };

struct CommandInfo {
    const char *name;
    std::vector<std::pair<Arg, const char *>> args; // kind + placeholder shown as a hint
};

static const std::vector<CommandInfo> &commandTable() {
    static const std::vector<CommandInfo> table = {
        {"help", {{Arg::Command, "[command]"}}},
        {"status", {}},
        {"sprites", {}},
        {"clones", {}},
        {"inspect", {{Arg::Sprite, "<name|@layer>"}}},
        {"inspectext", {{Arg::Sprite, "<name|@layer>"}}},
        {"bytecode", {{Arg::Sprite, "<name|@layer>"}}},
        {"touchmouse", {{Arg::Sprite, "<name|@layer>"}}},
        {"set", {{Arg::Var, "[sprite:]<var>"}, {Arg::Free, "<value>"}}},
        {"setprop", {{Arg::Prop, "[sprite:]<x|y|size|rotation|visible>"}, {Arg::Free, "<value>"}}},
        {"broadcast", {{Arg::Free, "<message>"}}},
        {"dist", {{Arg::Sprite, "<s1>"}, {Arg::Sprite, "<s2>"}}},
        {"touching", {{Arg::Sprite, "<s1>"}, {Arg::Sprite, "<s2>"}}},
        {"accurate", {{Arg::Free, "[0|1]"}}},
        {"mouse", {{Arg::Free, "<x>"}, {Arg::Free, "<y>"}, {Arg::Free, "[down]"}}},
        {"watch", {{Arg::Var, "[sprite:]<var>"}}},
        {"unwatch", {{Arg::Var, "[sprite:]<var>"}}},
        {"clearwatch", {}},
        {"flag", {}},
        {"stop", {}},
        {"pause", {}},
        {"resume", {}},
        {"step", {{Arg::Free, "[count]"}}},
        {"resizesvgs", {}},
        {"quit", {}},
        {"exit", {}},
    };
    return table;
}

static const CommandInfo *findCommand(const std::string &name) {
    for (const CommandInfo &c : commandTable()) {
        if (name == c.name) return &c;
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// Shared state. Heap-allocated and never freed on purpose: the reader thread is
// detached and may still be running when exit() runs static destructors.
// ---------------------------------------------------------------------------

struct Lock {
    SE_Mutex &m;
    explicit Lock(SE_Mutex &mutex) : m(mutex) { m.lock(); }
    ~Lock() { m.unlock(); }
};

// Names the completion callback may read from the reader thread. Refreshed from
// the main thread, which is the only one allowed to touch Scratch::sprites.
struct Snapshot {
    std::vector<std::string> sprites;                          // "Stage" first, then non-clone sprites
    std::map<std::string, std::vector<std::string>> variables; // sprite name -> variable names
};

struct State {
    replxx::Replxx rx;
    SE_Thread thread;
    SE_Mutex queueMutex;
    SE_Mutex snapshotMutex;
    std::queue<std::string> commands;
    Snapshot snapshot;
    bool interactive = false;
    std::atomic<bool> quit{false};
    std::atomic<bool> stopping{false};
    std::atomic<bool> readerRunning{false};
    std::atomic<int> pending{0}; // queued commands, readable without taking queueMutex
};
static State *S = nullptr;

static bool parseInt(const std::string &str, int &out) {
    if (str.empty()) return false;
    char *end = nullptr;
    errno = 0;
    long v = std::strtol(str.c_str(), &end, 10);
    if (errno != 0 || end == str.c_str() || v < INT_MIN || v > INT_MAX) return false;
    out = static_cast<int>(v);
    return true;
}

static bool parseFloat(const std::string &str, float &out) {
    if (str.empty()) return false;
    char *end = nullptr;
    float v = std::strtof(str.c_str(), &end);
    if (end == str.c_str()) return false;
    out = v;
    return true;
}

static Sprite *findSprite(const std::string &name) {
    if (name == "Stage") return Scratch::stageSprite;
    if (!name.empty() && name[0] == '@') {
        int layer;
        if (parseInt(name.substr(1), layer)) {
            for (Sprite *s : Scratch::sprites) {
                if (s->layer == layer) return s;
            }
            if (Scratch::stageSprite && Scratch::stageSprite->layer == layer) return Scratch::stageSprite;
        }
    }
    for (Sprite *s : Scratch::sprites) {
        if (s->name == name) return s;
    }
    return nullptr;
}

static std::vector<Sprite *> findSprites(const std::string &name) {
    std::vector<Sprite *> results;
    if (name == "Stage") {
        if (Scratch::stageSprite) results.push_back(Scratch::stageSprite);
        return results;
    }
    if (!name.empty() && name[0] == '@') {
        Sprite *s = findSprite(name);
        if (s) results.push_back(s);
        return results;
    }
    for (Sprite *s : Scratch::sprites) {
        if (s->name == name) results.push_back(s);
    }
    return results;
}

static List *findList(Sprite *target, const std::string &listName) {
    for (auto &[id, l] : target->lists) {
        if (l.name == listName) return &l;
    }
    return nullptr;
}

static std::string parseArg(std::stringstream &ss, bool restOfLine = false) {
    ss >> std::ws;
    std::string result;
    if (ss.peek() == '"') {
        ss.get();
        std::getline(ss, result, '"');
    } else if (restOfLine) {
        std::getline(ss, result);
    } else {
        ss >> result;
    }
    if (!result.empty() && result.back() == '\r') result.pop_back();
    return result;
}

// ---- output ---------------------------------------------------------------

void print(const std::string &text) {
    if (text.empty()) return;
    if (S) {
        // replxx redraws the prompt and any half-typed line around the text.
        S->rx.write(text.data(), static_cast<int>(text.size()));
    } else {
        std::fputs(text.c_str(), stdout);
        std::fflush(stdout);
    }
}

// ---- completion / hints / highlighting (reader thread) ----------------------

static size_t codepoints(const std::string &str, size_t bytes) {
    size_t n = 0;
    for (size_t i = 0; i < bytes && i < str.size(); i++) {
        if ((static_cast<unsigned char>(str[i]) & 0xC0) != 0x80) n++;
    }
    return n;
}

struct Tokens {
    std::vector<std::string> done; // finished words (quotes stripped)
    std::string current;           // word being typed (quotes stripped)
    size_t currentRawBytes = 0;    // bytes the word occupies in the input, quotes included
    bool currentQuoted = false;
};

// Mirrors parseArg(): words are space separated, "double quotes" group words.
static Tokens tokenize(const std::string &input) {
    Tokens t;
    std::string word;
    bool inWord = false, inQuote = false;
    size_t wordStart = 0;
    for (size_t i = 0; i < input.size(); i++) {
        char c = input[i];
        if (inQuote) {
            if (c == '"') inQuote = false;
            else word += c;
        } else if (c == '"') {
            if (!inWord) {
                inWord = true;
                wordStart = i;
            }
            inQuote = true;
            t.currentQuoted = true;
        } else if (c == ' ' || c == '\t') {
            if (inWord) {
                t.done.push_back(word);
                word.clear();
                inWord = false;
                t.currentQuoted = false;
            }
        } else {
            if (!inWord) {
                inWord = true;
                wordStart = i;
            }
            word += c;
        }
    }
    if (inWord) {
        t.current = word;
        t.currentRawBytes = input.size() - wordStart;
    } else {
        t.currentQuoted = false;
    }
    return t;
}

static Snapshot copySnapshot() {
    Lock l(S->snapshotMutex);
    return S->snapshot;
}

static std::string quoteIfNeeded(const std::string &name, bool force) {
    if (force || name.find_first_of(" \t") != std::string::npos) return "\"" + name + "\"";
    return name;
}

static void argCandidates(Arg kind, const Snapshot &snap, std::vector<std::string> &out) {
    static const char *props[] = {"x", "y", "size", "rotation", "visible"};
    switch (kind) {
    case Arg::Command:
        for (const CommandInfo &c : commandTable()) out.push_back(c.name);
        break;
    case Arg::Sprite:
        for (const std::string &n : snap.sprites) out.push_back(n);
        break;
    case Arg::Var:
        // No "sprite:" prefix means a stage (global) variable.
        for (const std::string &sprite : snap.sprites) {
            auto it = snap.variables.find(sprite);
            if (it == snap.variables.end()) continue;
            for (const std::string &v : it->second) out.push_back(sprite == "Stage" ? v : sprite + ":" + v);
        }
        break;
    case Arg::Prop:
        for (const char *p : props) out.push_back(p);
        for (const std::string &sprite : snap.sprites) {
            for (const char *p : props) out.push_back(sprite + ":" + p);
        }
        break;
    case Arg::Free:
        break;
    }
}

// Candidates for the word being typed, already formatted to replace it. Returns
// the argument kind in use through `kind`.
static std::vector<std::string> candidatesFor(const Tokens &t, Arg &kind) {
    std::vector<std::string> raw;
    kind = Arg::Free;
    if (t.done.empty()) {
        kind = Arg::Command;
    } else if (const CommandInfo *cmd = findCommand(t.done[0])) {
        size_t idx = t.done.size() - 1;
        if (idx < cmd->args.size()) kind = cmd->args[idx].first;
    }
    if (kind == Arg::Free) return {};

    argCandidates(kind, copySnapshot(), raw);
    std::vector<std::string> result;
    std::set<std::string> seen;
    for (const std::string &c : raw) {
        if (c.compare(0, t.current.size(), t.current) != 0) continue;
        std::string text = kind == Arg::Command ? c : quoteIfNeeded(c, t.currentQuoted);
        if (seen.insert(text).second) result.push_back(text);
    }
    return result;
}

static replxx::Replxx::completions_t onComplete(const std::string &input, int &contextLen) {
    replxx::Replxx::completions_t completions;
    Tokens t = tokenize(input);
    Arg kind;
    for (const std::string &c : candidatesFor(t, kind)) completions.emplace_back(c.c_str());
    contextLen = static_cast<int>(codepoints(input.substr(input.size() - t.currentRawBytes), t.currentRawBytes));
    return completions;
}

static replxx::Replxx::hints_t onHint(const std::string &input, int &contextLen, replxx::Replxx::Color &color) {
    replxx::Replxx::hints_t hints;
    Tokens t = tokenize(input);
    color = replxx::Replxx::Color::GRAY;
    contextLen = static_cast<int>(codepoints(input.substr(input.size() - t.currentRawBytes), t.currentRawBytes));

    if (!t.current.empty()) {
        Arg kind;
        for (const std::string &c : candidatesFor(t, kind)) hints.push_back(c);
        return hints;
    }
    // Nothing typed for this word yet: show its placeholder.
    if (t.done.empty()) return hints;
    if (const CommandInfo *cmd = findCommand(t.done[0])) {
        size_t idx = t.done.size() - 1;
        if (idx < cmd->args.size()) hints.push_back(cmd->args[idx].second);
    }
    return hints;
}

static void onHighlight(const std::string &input, replxx::Replxx::colors_t &colors) {
    size_t end = input.find_first_of(" \t");
    if (end == std::string::npos) end = input.size();
    size_t start = input.find_first_not_of(" \t");
    if (start == std::string::npos || start >= end) return;

    const std::string word = input.substr(start, end - start);
    const bool known = findCommand(word) != nullptr;
    // Still typing the command: a prefix of a real command is not an error yet.
    bool prefix = false;
    if (!known && end == input.size()) {
        for (const CommandInfo &c : commandTable()) {
            if (std::string(c.name).compare(0, word.size(), word) == 0) {
                prefix = true;
                break;
            }
        }
    }
    if (prefix) return;
    const size_t from = codepoints(input, start), to = codepoints(input, end);
    for (size_t i = from; i < to && i < colors.size(); i++) {
        colors[i] = known ? replxx::Replxx::Color::GREEN : replxx::Replxx::Color::BRIGHTRED;
    }
}

// ---- reader thread -------------------------------------------------------

static void loop(void *) {
    replxx::Replxx &rx = S->rx;
    S->readerRunning = true;

    if (S->interactive) print("Inspector active. Type 'help' for commands, Tab to complete, Ctrl+D to quit.\n");

    while (!S->stopping) {
        const char *line = rx.input("se> ");
        if (!line) {
            // Ctrl+D / Ctrl+C on a terminal asks the whole app to quit. EOF on a pipe
            // just means the script is done: leave the app running.
            if (S->interactive && !S->stopping) S->quit = true;
            break;
        }
        std::string cmd(line);
        if (cmd.find_first_not_of(" \t\r\n") == std::string::npos) continue;

        rx.history_add(cmd);
        Lock l(S->queueMutex);
        S->commands.push(std::move(cmd));
        S->pending++;
    }
    S->readerRunning = false;
}

void init() {
    if (S) return;
    active = true;
    S = new State(); // intentionally leaked, see State
    S->queueMutex.init();
    S->snapshotMutex.init();
#ifdef _WIN32
    S->interactive = _isatty(_fileno(stdin)) != 0;
#else
    S->interactive = isatty(STDIN_FILENO) != 0;
#endif

    replxx::Replxx &rx = S->rx;
    rx.set_max_history_size(256);
    rx.set_word_break_characters(" \t");
    rx.set_completion_callback(onComplete);
    rx.set_hint_callback(onHint);
    rx.set_highlighter_callback(onHighlight);
    rx.set_beep_on_ambiguous_completion(false);
    rx.set_double_tab_completion(false);
    rx.set_complete_on_empty(true);
    rx.install_window_change_handler();

    S->thread.create(loop, nullptr, 0, 1, -2, "Inspector");
    S->thread.detach();
}

bool quitRequested() {
    return S && S->quit.load();
}

void shutdown() {
    if (!S) return;
    S->stopping = true;
    if (!S->readerRunning.load() || !S->interactive) return;

    // The reader is blocked inside replxx with the terminal in raw mode. Wake it with
    // a key press so it restores the terminal, and give it a moment to do so.
    S->rx.emulate_key_press(replxx::Replxx::KEY::control('C'));
    for (int i = 0; i < 50 && S->readerRunning.load(); i++) SE_Thread::sleep(10);
}

// Resolves "Sprite:Var" or a bare "Var" (a stage/global variable) to its current value as text.
static bool readVariable(const std::string &target, std::string &value) {
    Sprite *owner = Scratch::stageSprite;
    std::string varName = target;
    size_t colon = target.find(':');
    if (colon != std::string::npos) {
        owner = nullptr;
        std::vector<Sprite *> matches = findSprites(target.substr(0, colon));
        for (Sprite *s : matches) {
            if (!s->isClone) owner = s;
        }
        if (!owner && !matches.empty()) owner = matches.front(); // only clones exist right now
        varName = target.substr(colon + 1);
    }
    if (!owner) return false;
    for (auto &[id, v] : owner->variables) {
        if (v.name == varName) {
            value = BlockExecutor::getVariableValueAs<Value>(&v).asString();
            return true;
        }
    }
    return false;
}

static void pollWatches(std::ostream &out) {
    for (WatchEntry &w : watchedVars) {
        std::string current;
        const bool found = readVariable(w.targetStr, current);
        if (!found) {
            if (w.seen) out << "[WATCH] " << w.targetStr << " : gone\n";
            w.seen = false;
            continue;
        }
        if (!w.seen) {
            // First sighting, or it came back (e.g. a clone was recreated).
            out << "[WATCH] " << w.targetStr << " = " << current << "\n";
        } else if (current != w.lastValue) {
            out << "[WATCH] " << w.targetStr << " : " << w.lastValue << " -> " << current << "\n";
        }
        w.lastValue = current;
        w.seen = true;
    }
}

void pollWatches() {
    if (!S || watchedVars.empty()) return;
    std::ostringstream out;
    pollWatches(out);
    print(out.str());
}

// Copies the names the reader thread needs for completion. Main thread only.
static void refreshSnapshot() {
    static unsigned tick = 0;
    if (tick++ % 60 != 0) return;

    Snapshot snap;
    std::set<std::string> seen;
    auto add = [&](Sprite *sprite, const std::string &name) {
        if (!seen.insert(name).second) return;
        snap.sprites.push_back(name);
        std::set<std::string> vars;
        for (auto &[id, v] : sprite->variables) vars.insert(v.name);
        snap.variables[name].assign(vars.begin(), vars.end());
    };
    if (Scratch::stageSprite) add(Scratch::stageSprite, "Stage");
    for (Sprite *sprite : Scratch::sprites) {
        if (sprite && !sprite->isClone && !sprite->isStage) add(sprite, sprite->name);
    }

    Lock l(S->snapshotMutex);
    S->snapshot = std::move(snap);
}

void processCommands() {
    if (!S) return;
    if (S->quit.load()) OS::toExit = true;
    refreshSnapshot();

    std::ostringstream out;
    // Run everything that is queued, not one command per frame. `step` ends the batch: the
    // commands after it must wait until the stepped frames have actually run.
    bool stepped = false;
    while (!stepped) {
        std::string line;
        {
            Lock l(S->queueMutex);
            if (S->commands.empty()) break;
            line = std::move(S->commands.front());
            S->commands.pop();
            S->pending--;
        }

        std::stringstream ss(line);
        std::string cmd;
        ss >> cmd;

        if (cmd == "help") {
            std::string subCmd = parseArg(ss, false);
            if (subCmd.empty()) {
                out << "\nInspector Commands (use 'help <cmd>' for more)\n"
                          << "[General]\n"
                          << "  help, status,    - Help, project status\n"
                          << "  sprites, clones,    - List all sprites and clones\n"
                          << "[Inspection]\n"
                          << "  inspect, inspectext      - Basic vs extended sprite data\n"
                          << "  dist, touching           - Spatial & collision checks\n"
                          << "[Variables & Lists]\n"
                          << "  set, setprop, broadcast  - Update data or trigger events\n"
                          << "  listadd, listremove, listset, listclear\n"
                          << "[Monitoring]\n"
                          << "  watch, unwatch, clearwatch - Real-time variable tracking\n"
                          << "[Control]\n"
                          << "  flag, stop               - Start or stop project execution\n"
                          << "  pause, resume, step [n]  - Freeze, unfreeze, or advance n frames (prints STEP_DONE)\n"
                          << "  quit, exit               - Close Scratch Everywhere (Ctrl+D / Ctrl+C also work)\n"
                          << "[Input & collision]\n"
                          << "  mouse <x> <y> [down]     - Set the mouse position and button\n"
                          << "  accurate [0|1]           - Get or set accurate collision\n"
                          << "  touchmouse               - Mouse collision diagnostics for a sprite\n"
                          << "[Misc]\n"
                          << "  resizesvgs               - Re-rasterise SVG costumes\n"
                          << "[Bytecode]\n"
                          << "  bytecode                 - Dump a sprite's compiled bytecode chunk\n"
                          << "Syntax: Use 'SpriteName:Var' for locals, '@Layer' for specefic sprite at a certain layer (including stage and clones).\n"
                          << "Names with spaces go in \"double quotes\". Tab completes commands, sprites and variables.\n\n";
            } else if (subCmd == "inspect" || subCmd == "inspectext") {
                out << "Usage: " << subCmd << " <name or @layer>\n"
                          << "Prints transform, variables, and lists. 'inspectext' adds effects, audio, pen, and full lists.\n";
            } else if (subCmd == "set" || subCmd == "setprop") {
                out << "Usage: " << subCmd << " [sprite:]<name> <value>\n"
                          << "Updates vars or properties (x, y, size, rotation, visible).\n"
                          << "If using a name instead of @layer, all clones of that name are updated.\n";
            } else if (subCmd == "watch") {
                out << "Usage: watch [sprite:]<var>\n"
                          << "Prints a log whenever the variable's value changes during a tick.\n";
            } else if (subCmd == "dist" || subCmd == "touching") {
                out << "Usage: " << subCmd << " <s1> <s2>\n"
                          << "Check distance or if two sprites are colliding. name or @layer supported.\n";
            } else if (subCmd == "listset" || subCmd == "listadd" || subCmd == "listremove" || subCmd == "listclear") {
                out << "List commands use 1-based indexing.\n"
                          << "Example: listset Sprite1:myList 1 newItem\n";
            } else if (subCmd == "bytecode") {
                out << "Usage: bytecode <name or @layer>\n"
                          << "Dumps the sprite's compiled BytecodeChunk: scripts, procedures, and the full\n"
                          << "instruction listing. Most things still show up as EscapeToLegacyThread /\n"
                          << "CallLegacyReporter -- that's expected, only a few opcodes are compiled so far.\n"
                          << "Prints a message instead if the sprite has no compiled bytecode.\n";
            } else {
                out << "No extra info for '" << subCmd << "'.\n";
            }
        } else if (cmd == "sprites" || cmd == "clones") {
            bool onlyClones = (cmd == "clones");
            out << "Sprites (front to back):\n";
            SpeechManager *sm = Render::getSpeechManager();
            for (Sprite *s : Scratch::sprites) {
                if (onlyClones && !s->isClone) continue;
                out << s->name << " | Vis: " << (s->visible ? "true" : "false") << " | Pos: (" << s->xPosition << ", " << s->yPosition << ") | Layer: " << s->layer;
                if (sm) {
                    std::string text = sm->getSpeechText(s);
                    if (!text.empty()) {
                        out << " | " << sm->getSpeechStyle(s) << ": \"" << text << "\"";
                    }
                }
                out << "\n";
            }
        } else if (cmd == "status") {
            out << "Status:\n"
                      << "FPS target: " << Scratch::FPS << "\n"
                      << "Clones: " << Scratch::cloneCount << "/" << Scratch::maxClones << "\n"
                      << "Threads running: " << BlockExecutor::threads.size() << "\n"
                      << "Pools: States=" << Pools::states.size() << ", Threads=" << Pools::threads.size() << "\n"
                      << "Timer: " << (BlockExecutor::timer.getTimeMs() / 1000.0) << "s\n"
                      << "Turbo mode: " << (Scratch::turbo ? "ON" : "OFF") << "\n";
        } else if (cmd == "inspect" || cmd == "inspectext") {
            bool extended = (cmd == "inspectext");
            std::string spriteName = parseArg(ss, true);
            Sprite *target = findSprite(spriteName);

            if (!target) {
                out << "Sprite '" << spriteName << "' not found.\n";
            } else {
                out << "Sprite: " << target->name << (target->isStage ? " (Stage)" : "") << "\n"
                          << "Position: (" << target->xPosition << ", " << target->yPosition << ")\n"
                          << "Rotation: " << target->rotation << "\n"
                          << "Size: " << target->size << "%\n"
                          << "Visible: " << (target->visible ? "true" : "false") << "\n"
                          << "Layer: " << target->layer << "\n"
                          << "Is Clone: " << (target->isClone ? "true" : "false") << "\n"
                          << "Costumes: " << target->costumes.size() << " (Current: " << target->currentCostume << ")\n"
                          << "Sounds: " << target->sounds.size() << "\n";

                if (extended) {
                    out << "--- Extended Info ---\n"
                              << "Draggable: " << (target->draggable ? "true" : "false") << "\n"
                              << "To Delete: " << (target->toDelete ? "true" : "false") << "\n"
                              << "Effects: [Ghost: " << target->ghostEffect << ", Brightness: " << target->brightnessEffect << ", Color: " << target->colorEffect << "]\n"
                              << "Audio: [Volume: " << target->volume << ", Pitch: " << target->pitch << ", Pan: " << target->pan << "]\n"
                              << "Rotation Style: " << (target->rotationStyle == Sprite::ALL_AROUND ? "all around" : (target->rotationStyle == Sprite::LEFT_RIGHT ? "left-right" : "none")) << "\n"
                              << "Dimensions: " << target->spriteWidth << "x" << target->spriteHeight << "\n"
                              << "Pen: [Down: " << (target->penData.down ? "true" : "false") << ", Size: " << target->penData.size << ", Hue: " << target->penData.color.hue << ", Sat: " << target->penData.color.saturation << ", Bri: " << target->penData.color.brightness << ", Shade: " << target->penData.shade << "]\n"
                              << "TTS: [Gender: " << target->textToSpeechData.gender << ", Lang: " << target->textToSpeechData.language << "]\n";
                }

                out << "- Variables:\n";
                for (auto &[id, v] : target->variables) {
                    out << "  " << v.name << " = " << BlockExecutor::getVariableValueAs<Value>(&v).asString() << "\n";
                }
                out << "- Lists:\n";
                for (auto &[id, l] : target->lists) {
                    out << "  " << l.name << " (length " << l.items.size() << ")\n";
                    if (!extended && l.items.size() > 10) {
                        for (size_t i = 0; i < 10; i++) {
                            out << "    [" << i + 1 << "] " << l.items[i].asString() << "\n";
                        }
                        out << "    ... and " << (l.items.size() - 10) << " more. Use inspectext to see all.\n";
                    } else {
                        for (size_t i = 0; i < l.items.size(); i++) {
                            out << "    [" << i + 1 << "] " << l.items[i].asString() << "\n";
                        }
                    }
                }
            }
        } else if (cmd == "set") {
            std::string targetStr = parseArg(ss, false);
            std::string valStr = parseArg(ss, true);
            size_t colon = targetStr.find(':');
            if (colon == std::string::npos) {
                if (Scratch::stageSprite) {
                    for (auto &[id, v] : Scratch::stageSprite->variables) {
                        if (v.name == targetStr) {
                            v.value = Value(valStr);
                            out << "Set global " << targetStr << " = " << valStr << "\n";
                            break;
                        }
                    }
                }
            } else {
                std::string spriteName = targetStr.substr(0, colon);
                std::string varName = targetStr.substr(colon + 1);
                for (Sprite *s : findSprites(spriteName)) {
                    for (auto &[id, v] : s->variables) {
                        if (v.name == varName) v.value = Value(valStr);
                    }
                }
            }
        } else if (cmd == "setprop") {
            std::string targetStr = parseArg(ss, false);
            std::string valStr = parseArg(ss, true);
            std::string spriteName = "Stage", prop = targetStr;
            size_t colon = targetStr.find(':');
            if (colon != std::string::npos) {
                spriteName = targetStr.substr(0, colon);
                prop = targetStr.substr(colon + 1);
            }
            for (Sprite *target : findSprites(spriteName)) {
                float num = 0;
                bool isNum = parseFloat(valStr, num);
                if (prop == "x") {
                    if (isNum) target->xPosition = num;
                } else if (prop == "y") {
                    if (isNum) target->yPosition = num;
                } else if (prop == "size") {
                    if (isNum) target->size = num;
                } else if (prop == "rotation") {
                    if (isNum) target->rotation = num;
                } else if (prop == "visible") target->visible = (valStr == "true" || valStr == "1");
            }
        } else if (cmd == "resizesvgs") {
            Render::resizeSVGs();
            out << "Resized SVGs.\n";
        } else if (cmd == "pause") {
            paused = true;
            stepsRemaining = 0;
            out << "Paused.\n";
        } else if (cmd == "resume") {
            paused = false;
            stepsRemaining = 0;
            out << "Resumed.\n";
        } else if (cmd == "step") {
            std::string countStr = parseArg(ss, false);
            int count = 1;
            parseInt(countStr, count);
            paused = true;
            stepsRemaining += count;
            stepped = true;
            out << "Stepping " << count << ".\n";
        } else if (cmd == "broadcast") {
            std::string name = parseArg(ss, true);
            std::transform(name.begin(), name.end(), name.begin(), ::tolower);
            for (auto &spr : Scratch::sprites) {
                if (spr->hatsFor("event_whenbroadcastreceived").empty()) continue;
                for (Block *hat : spr->hatsFor("event_whenbroadcastreceived")) {
                    std::string broadcastOption = Scratch::getFieldValue(*hat, "BROADCAST_OPTION");
                    std::transform(broadcastOption.begin(), broadcastOption.end(), broadcastOption.begin(), ::tolower);
                    if (broadcastOption == name) {
                        BlockExecutor::startHat(spr, hat);
                    }
                }
            }
            out << "Broadcasted '" << name << "'.\n";
        } else if (cmd == "dist") {
            std::string s1Name = parseArg(ss, false), s2Name = parseArg(ss, false);
            Sprite *s1 = findSprite(s1Name), *s2 = findSprite(s2Name);
            if (s1 && s2) out << "Distance: " << sqrt(pow(s1->xPosition - s2->xPosition, 2) + pow(s1->yPosition - s2->yPosition, 2)) << "\n";
        } else if (cmd == "touching") {
            std::string s1Name = parseArg(ss, false), s2Name = parseArg(ss, false);
            Sprite *s1 = findSprite(s1Name), *s2 = findSprite(s2Name);
            if (s1 && s2) out << (Scratch::isColliding("sprite", s1, s2) ? "YES\n" : "NO\n");
        } else if (cmd == "touchmouse") {
            std::string sName = parseArg(ss, false);
            Sprite *s = findSprite(sName);
            if (s) {
                out << "mousePointer: (" << Input::mousePointer.x << ", " << Input::mousePointer.y << ")\n"
                          << "sprite pos: (" << s->xPosition << ", " << s->yPosition << ")\n"
                          << "isColliding(mouse): " << (Scratch::isColliding("mouse", s) ? "YES" : "NO") << "\n"
                          << "pointInSpriteFast: " << (collision::pointInSpriteFast(s, Input::mousePointer.x, Input::mousePointer.y) ? "YES" : "NO") << "\n"
                          << "pointInSprite: " << (collision::pointInSprite(s, Input::mousePointer.x, Input::mousePointer.y) ? "YES" : "NO") << "\n";
                collision::AABB box = collision::getSpriteBounds(s);
                out << "AABB: left=" << box.left << " right=" << box.right << " top=" << box.top << " bottom=" << box.bottom << "\n";

                auto &costume = s->costumes[s->currentCostume];
                auto imgFind = Scratch::costumeImages.find(costume.fullName);
                if (imgFind != Scratch::costumeImages.end()) {
                    out << "image: w=" << imgFind->second->getWidth() << " h=" << imgFind->second->getHeight() << "\n";
                }
                auto freshMask = collision::generateCollisionMask(s, 1);
                auto mask = freshMask;
                if (mask) {
                    out << "mask: w=" << mask->width << " h=" << mask->height
                              << " scaleFactor=" << mask->scaleFactor << " maxRadius=" << mask->maxRadius << "\n"
                              << "rotationCenter: (" << costume.rotationCenterX << ", " << costume.rotationCenterY << ")\n"
                              << "costume.isSVG=" << costume.isSVG << " bitmapResolution=" << costume.bitmapResolution << "\n"
                              << "sprite.size=" << s->size << "\n";
                    int opaqueCount = 0;
                    for (unsigned int yy = 0; yy < mask->height; yy++) {
                        for (unsigned int xx = 0; xx < mask->width; xx++) {
                            if (mask->getPixel(xx, yy)) opaqueCount++;
                        }
                    }
                    out << "opaquePixels=" << opaqueCount << " / " << (mask->width * mask->height) << "\n";
                } else out << "mask: null\n";
            } else out << "not found\n";
        } else if (cmd == "accurate") {
            std::string valStr = parseArg(ss, false);
            if (!valStr.empty()) Scratch::accurateCollision = (valStr == "1" || valStr == "true");
            out << "accurateCollision=" << (Scratch::accurateCollision ? "true" : "false") << "\n";
        } else if (cmd == "mouse") {
            std::string xStr = parseArg(ss, false), yStr = parseArg(ss, false), downStr = parseArg(ss, false);
            int parsed;
            if (parseInt(xStr, parsed)) Input::mousePointer.x = parsed;
            if (parseInt(yStr, parsed)) Input::mousePointer.y = parsed;
            if (!downStr.empty()) Input::mousePointer.isPressed = (downStr == "true" || downStr == "1" || downStr == "down");
            out << "mouse: x=" << Input::mousePointer.x << " y=" << Input::mousePointer.y
                      << " down=" << (Input::mousePointer.isPressed ? "true" : "false") << "\n";
        } else if (cmd == "watch") {
            std::string target = parseArg(ss, true);
            if (target.empty()) {
                if (watchedVars.empty()) out << "Nothing is being watched. Usage: watch [sprite:]<var>\n";
                for (const WatchEntry &w : watchedVars) out << "  " << w.targetStr << (w.seen ? " = " + w.lastValue : " (not found)") << "\n";
            } else if (std::any_of(watchedVars.begin(), watchedVars.end(), [&](const WatchEntry &w) { return w.targetStr == target; })) {
                out << "Already watching '" << target << "'.\n";
            } else {
                watchedVars.push_back({target, "", false});
                std::string current;
                if (readVariable(target, current)) {
                    watchedVars.back().lastValue = current;
                    watchedVars.back().seen = true;
                    out << "Watching '" << target << "' (currently " << current << ").\n";
                } else {
                    out << "Watching '" << target << "' (not found yet, will report when it exists).\n";
                }
            }
        } else if (cmd == "unwatch") {
            std::string target = parseArg(ss, true);
            auto it = std::find_if(watchedVars.begin(), watchedVars.end(), [&](const WatchEntry &w) { return w.targetStr == target; });
            if (it != watchedVars.end()) {
                watchedVars.erase(it);
                out << "Stopped watching '" << target << "'.\n";
            } else {
                out << "'" << target << "' is not being watched.\n";
            }
        } else if (cmd == "clearwatch") {
            out << "Cleared " << watchedVars.size() << " watch(es).\n";
            watchedVars.clear();
        } else if (cmd == "flag") {
            Scratch::greenFlagClicked();
        } else if (cmd == "stop") {
            Scratch::stopClicked();
        } else if (cmd == "bytecode") {
            std::string spriteName = parseArg(ss, true);
            Sprite *target = findSprite(spriteName);
            if (!target) {
                out << "Sprite '" << spriteName << "' not found.\n";
            } else if (!target->bytecode) {
                out << "Sprite '" << target->name << "' has no compiled bytecode.\n";
            } else {
                out << "Sprite: " << target->name << (target->isStage ? " (Stage)" : "") << "\n"
                          << BytecodeDisassembler::disassemble(*target->bytecode, target->bytecodeLink.get());
            }
        } else if (cmd == "quit" || cmd == "exit") {
            out << "Exiting.\n";
            S->quit = true;
            OS::toExit = true;
        } else if (!cmd.empty()) {
            out << "Unknown command '" << cmd << "'. Type 'help' for the list.\n";
        }
    }

    pollWatches(out);
    print(out.str());
}

void processPending() {
    if (S && S->pending.load(std::memory_order_relaxed) > 0) processCommands();
}

} // namespace Inspector

#else

namespace Inspector {
void init() {}
void processCommands() {}
void processPending() {}
void shutdown() {}
void pollWatches() {}
bool quitRequested() { return false; }
void print(const std::string &) {}
} // namespace Inspector

#endif
