#include <jsext/manager.hpp>

#include <blockExecutor.hpp>
#include <filesystem.hpp>
#include <fstream>
#include <js/context.hpp>
#include <log.hpp>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <os.hpp>
#include <parser/parser.hpp>
#include <runtime.hpp>
#include <sstream>
#include <translation.hpp>
#include <types.hpp>
#include <vector>

#ifdef USE_BUNDLE
#include <bundle_archives.hpp>
#endif

namespace {

struct LoadedFile {
    std::string filename;
    js::Context context;
};

std::vector<std::shared_ptr<LoadedFile>> &loadedFiles() {
    static std::vector<std::shared_ptr<LoadedFile>> files;
    return files;
}

js::Scalar valueToScalar(const Value &value) {
    if (value.isUndefined()) return std::monostate{};
    if (value.isBoolean()) return value.asBoolean();
    if (value.isDouble() && !value.isStringTyped()) return value.asDouble();
    return value.asString();
}

Value scalarToValue(const js::Scalar &scalar) {
    if (const auto *b = std::get_if<bool>(&scalar)) return Value(*b);
    if (const auto *d = std::get_if<double>(&scalar)) return Value(*d);
    if (const auto *s = std::get_if<std::string>(&scalar)) return Value(*s);
    return Value(std::string());
}

js::ObjectArg collectArguments(Block *block, ScriptThread *thread, Sprite *sprite) {
    js::ObjectArg args;

    for (const auto &input : block->inputs) {
        if (input.first.compare(0, 8, "SUBSTACK") == 0) continue;

        Value value;
        if (!Scratch::getInputValue(block, input.first, thread, sprite, value)) continue;
        args.emplace_back(input.first, valueToScalar(value));
    }
    for (const auto &field : block->fields)
        args.emplace_back(field.first, js::Scalar(field.second.value));
    return args;
}

void registerBlock(const std::weak_ptr<LoadedFile> &weakFile, int extensionIndex, const std::string &extensionId, const std::string &opcode, bool returnsValue) {
    BlockExecutor::getHandlers()[extensionId + "_" + opcode] = BlockFunc([weakFile, extensionIndex, extensionId, opcode, returnsValue](Block *block, ScriptThread *thread, Sprite *sprite, Value *outValue) -> BlockResult {
        auto file = weakFile.lock();
        if (!file) return BlockResult::CONTINUE;

        auto result = file->context.call("__se.runBlock", {static_cast<double>(extensionIndex), opcode, collectArguments(block, thread, sprite)});
        (void)file->context.runPendingJobs();
        if (!result.has_value()) {
            Log::logCritical("Error running JS extension block '" + extensionId + "_" + opcode + "': " + result.error(), false);
            return BlockResult::CONTINUE;
        }
        if (returnsValue && outValue) *outValue = scalarToValue(*result);
        return BlockResult::CONTINUE;
    });
}

std::optional<std::string> readTextFile(const std::string &path) {
    if (!FileSystem::fileExists(path)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::stringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

std::optional<std::string> readAsset(const std::string &path) {
#ifdef USE_BUNDLE
    auto assets = Bundle::assets();
    auto found = assets.find(path);
    if (!found) return std::nullopt;
    return assets.load_text(found.value());
#else
    return readTextFile(path);
#endif
}

} // namespace

bool jsext::loadSource(const std::string &source, const std::string &filename) {
    auto file = std::make_shared<LoadedFile>();
    file->filename = filename;

    file->context.defineNative("__se.log", [filename](const std::vector<js::Scalar> &args) -> js::Scalar {
        const std::string level = args.size() > 0 && std::holds_alternative<std::string>(args[0]) ? std::get<std::string>(args[0]) : "log";
        const std::string text = args.size() > 1 && std::holds_alternative<std::string>(args[1]) ? std::get<std::string>(args[1]) : "";
        const std::string message = "[" + filename + "] " + text;
        if (level == "error") Log::logError(message);
        else if (level == "warn") Log::logWarning(message);
        else Log::log(message);
        return std::monostate{};
    });

    file->context.defineNative("__se.locale", [](const std::vector<js::Scalar> &) -> js::Scalar {
        std::string locale = TranslationManager::getLoadedLanguage().key;
        for (char &c : locale)
            if (c == '_') c = '-';
        return locale.empty() ? std::string("en") : locale;
    });

    const auto shim = readAsset(OS::getRomFSLocation() + "gfx/js/scratch.js");
    if (!shim) {
        Log::logCritical("Failed to find the JS extension shim (gfx/js/scratch.js).", false);
        return false;
    }
    if (auto r = file->context.eval(*shim, "scratch-shim.js"); !r.has_value()) {
        Log::logCritical("Failed to initialize the JS extension environment: " + r.error(), false);
        return false;
    }
    if (auto r = file->context.eval(source, filename); !r.has_value()) {
        Log::logCritical("Error while running JS extension '" + filename + "': " + r.error(), false);
        return false;
    }
    (void)file->context.runPendingJobs();

    auto infoJson = file->context.call("__se.collectInfo");
    if (!infoJson.has_value() || !std::holds_alternative<std::string>(*infoJson)) {
        Log::logCritical("JS extension '" + filename + "' failed to describe itself: " + (infoJson.has_value() ? std::string("getInfo() returned nothing") : infoJson.error()), false);
        return false;
    }

    nlohmann::json info = nlohmann::json::parse(std::get<std::string>(*infoJson), nullptr, false);
    if (!info.is_array() || info.empty()) {
        Log::logCritical("JS extension '" + filename + "' did not register an extension.", false);
        return false;
    }

    std::weak_ptr<LoadedFile> weakFile = file;
    for (const auto &extension : info) {
        const std::string id = extension.value("id", "");
        const int index = extension.value("index", 0);
        for (const auto &menu : extension["menus"])
            Parser::getShadowBlocks()[id + "_menu_" + menu.get<std::string>()] = menu.get<std::string>();

        for (const auto &block : extension["blocks"]) {
            const std::string opcode = block.value("opcode", "");
            const std::string type = block.value("blockType", "command");
            if (type == "command") registerBlock(weakFile, index, id, opcode, false);
            else if (type == "reporter" || type == "Boolean") registerBlock(weakFile, index, id, opcode, true);
            else if (type == "button" || type == "label" || type == "xml") continue; // editor-only
            else Log::logWarning("JS extension '" + id + "': block type '" + type + "' (" + opcode + ") is not supported yet.");
        }
        Log::log("Loaded JS extension: " + id);
    }

    loadedFiles().push_back(std::move(file));
    return true;
}

bool jsext::loadById(const std::string &extensionId) {
    const std::string relative = "extensions/" + extensionId + ".js";

    std::optional<std::string> source = readAsset(OS::getRomFSLocation() + relative);
    if (!source) source = readTextFile(OS::getScratchFolderLocation() + relative);
    if (!source) return false;

    return loadSource(*source, extensionId + ".js");
}

bool jsext::active() {
    return !loadedFiles().empty();
}

void jsext::cleanup() {
    loadedFiles().clear();
}
