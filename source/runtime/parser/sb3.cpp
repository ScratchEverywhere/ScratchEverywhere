#ifdef ENABLE_JS_EXTENSIONS
#include <jsext/manager.hpp>
#endif
#include "blockExecutor.hpp"
#include "bytecode_cache.hpp"
#include "bytecode_compiler.hpp"
#include "gamepad_config.hpp"
#include "parser.hpp"
#include "types.hpp"
#include "zip_project_loader.hpp"
#include <algorithm>
#include <image.hpp>
#include <input.hpp>
#include <limits>
#include <log.hpp>
#include <math.hpp>
#include <memory>
#include <renderer.hpp>
#include <runtime.hpp>
#include <translation.hpp>
#include <unordered_set>
#include <unzip.hpp>
#include <variant>
#ifdef __PLAYDATE__
#include <renderers/playdate/dither.hpp>
#endif

#ifdef SE_BYTECODE_STATS
#include "bytecode_analysis.hpp"
#include "bytecode_disassembler.hpp"
#include "bytecode_executor.hpp"
#include <cstdlib>
#include <fstream>
#include <log.hpp>
#include <map>

namespace {
std::string describe(const char *label, const BytecodeAnalysisStats &t, uint32_t entries, uint32_t failed) {
    return std::string("[analysis total, ") + label + "] entries=" + std::to_string(entries) + " failed=" + std::to_string(failed) +
           " instrs=" + std::to_string(t.reachable) +
           " demotedAccesses=" + std::to_string(t.demotedAccessesKnown) + "/" + std::to_string(t.demotedAccesses) +
           " pushVarValue=" + std::to_string(t.pushVarValueKnown) + "/" + std::to_string(t.pushVarValue) +
           " storeVarValue=" + std::to_string(t.storeVarValueKnown) + "/" + std::to_string(t.storeVarValue) +
           " convertValueTo*=" + std::to_string(t.convertValueToTypedKnown) + "/" + std::to_string(t.convertValueToTyped) +
           " pushArg=" + std::to_string(t.pushArgKnown) + "/" + std::to_string(t.pushArg) +
           " procCalls(keep facts)=" + std::to_string(t.procedureCallsKeepingFacts) + "/" + std::to_string(t.procedureCalls) +
           " valueCalls(typed)=" + std::to_string(t.procedureValueCallsTyped) + "/" + std::to_string(t.procedureValueCalls);
}

void logBytecodeAnalysis() {
    std::vector<BytecodeProgramAnalysis::Input> inputs;
    for (Sprite *sprite : Scratch::sprites) {
        if (!sprite->bytecode || !sprite->bytecodeLink) continue;
        if (const char *dumpPath = std::getenv("SE_DUMP_BYTECODE")) {
            std::ofstream(std::string(dumpPath) + "." + sprite->name + ".txt") << BytecodeDisassembler::disassemble(*sprite->bytecode, sprite->bytecodeLink.get());
        }
        inputs.push_back({sprite->name, sprite->bytecode.get(), sprite->bytecodeLink.get()});
    }

    for (int mode = 0; mode < 2; mode++) {
        BytecodeAnalysisStats total;
        uint32_t entries = 0, failed = 0;
        for (const auto &input : inputs) {
            BytecodeAnalysisPolicy policy;
            policy.interprocedural = mode == 1;
            BytecodeAnalysis analysis(*input.chunk, *input.link, policy);
            analysis.run();
            const BytecodeAnalysisStats &st = analysis.stats();
            total.reachable += st.reachable;
            total.demotedAccesses += st.demotedAccesses;
            total.demotedAccessesKnown += st.demotedAccessesKnown;
            total.pushVarValue += st.pushVarValue;
            total.pushVarValueKnown += st.pushVarValueKnown;
            total.storeVarValue += st.storeVarValue;
            total.storeVarValueKnown += st.storeVarValueKnown;
            total.convertValueToTyped += st.convertValueToTyped;
            total.convertValueToTypedKnown += st.convertValueToTypedKnown;
            total.pushArg += st.pushArg;
            total.pushArgKnown += st.pushArgKnown;
            total.procedureCalls += st.procedureCalls;
            total.procedureCallsKeepingFacts += st.procedureCallsKeepingFacts;
            total.procedureValueCalls += st.procedureValueCalls;
            total.procedureValueCallsTyped += st.procedureValueCallsTyped;
            entries += static_cast<uint32_t>(analysis.entries().size());
            for (const BytecodeEntryResult &e : analysis.entries()) {
                if (!e.ok) failed++;
            }
        }
        Log::log(describe(mode == 0 ? "per chunk, no procedure summaries" : "per chunk, procedure summaries", total, entries, failed));
    }

    for (int warpKeeps = 0; warpKeeps < 2; warpKeeps++) {
        BytecodeProgramAnalysis::Environment environment;
        environment.customExtensions = !Scratch::extensions.empty();
#ifdef ENABLE_JS_EXTENSIONS
        environment.customExtensions = environment.customExtensions || jsext::active();
#endif
        for (const auto &[id, monitor] : Render::monitors) {
            if (monitor.mode == "slider") environment.sliderVariables.insert(id);
        }
        BytecodeAnalysisPolicy policy;
        policy.warpYieldForgets = warpKeeps != 1;
        BytecodeProgramAnalysis program(inputs, environment, policy);
        const bool ok = program.run();

        uint32_t entries = 0, failed = 0;
        for (const auto &analysis : program.chunks()) {
            entries += static_cast<uint32_t>(analysis->entries().size());
            for (const BytecodeEntryResult &e : analysis->entries()) {
                if (!e.ok) failed++;
            }
        }
        Log::log(describe(warpKeeps == 0 ? "whole program" : "whole program, warp yields keep facts",
                          program.totalStats(), entries, failed) +
                 (ok ? "" : " NOT VERIFIED"));
        if (const char *check = std::getenv("SE_FACT_CHECK")) {
            if (warpKeeps == (std::string(check) == "warp" ? 1 : 0)) {
                for (size_t i = 0; i < program.inputs().size(); i++) {
                    BytecodeExecutor::factTables[program.inputs()[i].chunk] = program.chunks()[i]->readFacts();
                }
            }
        }
        if (warpKeeps == 0) Log::log("[analysis variables] " + program.variableReport().substr(0, program.variableReport().find('\n')));
    }
}
} // namespace
#endif

static std::string resolveReferenceSb3(Sprite *sprite, const std::string &id, const std::string &name, bool list) {
    Sprite *stage = Scratch::stageSprite;
    if (list) {
        if (sprite->lists.count(id) != 0 || (stage != nullptr && stage->lists.count(id) != 0)) return id;
        for (const auto &[listId, existing] : sprite->lists)
            if (existing.name == name) return listId;
        if (stage != nullptr && stage != sprite) {
            for (const auto &[listId, existing] : stage->lists)
                if (existing.name == name) return listId;
        }
        return id;
    }
    if (sprite->variables.count(id) != 0 || (stage != nullptr && stage->variables.count(id) != 0)) return id;
    for (const auto &[variableId, existing] : sprite->variables)
        if (existing.name == name) return variableId;
    if (stage != nullptr && stage != sprite) {
        for (const auto &[variableId, existing] : stage->variables)
            if (existing.name == name) return variableId;
    }
    Scratch::unresolvedVariableNames.emplace(id, name);
    return id;
}

static void resolveFieldReferencesSb3(Sprite *sprite, size_t firstBlock) {
    for (size_t i = firstBlock; i < Scratch::blocks.size(); i++) {
        Block *block = Scratch::blocks[i];
        for (auto &[name, field] : block->fields) {
            if (field.id.empty() || (name != "VARIABLE" && name != "LIST")) continue;
            field.id = resolveReferenceSb3(sprite, field.id, field.value, name == "LIST");
        }
    }
}

static sejson::Value sb3InputPrimitive(const sejson::Value &inputValue) {
    if (!inputValue.is_array()) return inputValue;
    return inputValue[1];
}

static std::string shadowFieldValue(Block &shadow, const std::string &fieldName) {
    if (shadow.fieldMap.find(fieldName) == shadow.fieldMap.end() && shadow.fields.size() == 1) return shadow.fields.front().second.value;
    return Scratch::getFieldValue(shadow, fieldName);
}

Sprite *Parser::loadSpriteSb3(const sejson::Value &target, bool useBytecodeCache) {
    Sprite *newSprite = new Sprite();

    // Basic properties
    if (target.contains("name")) {
        newSprite->name = target["name"].get<std::string>();
    }
    if (target.contains("isStage")) {
        newSprite->isStage = target["isStage"].get<bool>();
        if (newSprite->isStage) {
            Scratch::stageSprite = newSprite;
            loadAdvancedProjectSettingsSb3(target);
        }
    }

    Parser::log(newSprite->name + " (" + std::string(newSprite->isStage ? "Stage" : "Sprite") + ")");

    if (target.contains("draggable")) {
        newSprite->draggable = target["draggable"].get<bool>();
    }
    if (target.contains("visible")) {
        newSprite->visible = target["visible"].get<bool>();
    } else {
        newSprite->visible = true;
    }
    if (target.contains("currentCostume")) {
        newSprite->currentCostume = target["currentCostume"].get<int>();
    }
    if (target.contains("volume")) {
        newSprite->volume = target["volume"].get<double>();
    }
    if (target.contains("x")) {
        newSprite->xPosition = target["x"].get<double>();
    }
    if (target.contains("y")) {
        newSprite->yPosition = target["y"].get<double>();
    }
    if (target.contains("size")) {
        newSprite->size = target["size"].get<double>();
    } else {
        newSprite->size = 100;
    }
    if (target.contains("direction")) {
        newSprite->rotation = target["direction"].get<double>();
    } else {
        newSprite->rotation = 90;
    }
    if (target.contains("layerOrder")) {
        newSprite->layer = target["layerOrder"].get<int>();
    } else {
        newSprite->layer = 0;
    }
    if (target.contains("rotationStyle")) {
        std::string style = target["rotationStyle"].get<std::string>();
        if (style == "all around")
            newSprite->rotationStyle = newSprite->ALL_AROUND;
        else if (style == "left-right")
            newSprite->rotationStyle = newSprite->LEFT_RIGHT;
        else
            newSprite->rotationStyle = newSprite->NONE;
    }
    newSprite->isClone = false;

    // Variables
    if (target.contains("variables") && !target["variables"].empty()) {
        Parser::log("\tVariables:");
        std::unordered_map<std::string, std::string> idByName;
        for (const auto &[id, data] : target["variables"].items()) {
            Variable newVariable;
            newVariable.id = id;
            newVariable.name = data[0];
            Value value = Value::fromJson(data[1]);

            if (value.isDouble()) {
                newVariable.value = value.get<double>();
            } else if (value.isString()) {
                newVariable.value = value.getStringPtr();
            } else if (value.isBoolean()) {
                newVariable.value = value.get<bool>();
            } else {
                newVariable.value = std::move(value);
            }

#ifdef ENABLE_CLOUDVARS
            newVariable.cloud = data.size() == 3;
            Scratch::cloudProject = Scratch::cloudProject || newVariable.cloud;
#endif
            const auto [first, added] = idByName.emplace(newVariable.name, newVariable.id);
            if (!added) newSprite->firstVariableIds.emplace(first->first, first->second);
            newSprite->variables[newVariable.id] = newVariable;
            // Parser::log("\t\t" + newVariable.name + " = " + newVariable.value.asString()); // TODO: reimplement
        }
    }

    // Lists
    if (target.contains("lists") && !target["lists"].empty()) {
        Parser::log("\tLists:");
        for (const auto &[id, data] : target["lists"].items()) {
            auto result = newSprite->lists.try_emplace(std::string(id)).first;
            List &newList = result->second;
            newList.id = id;
            newList.name = data[0];
            newList.items.reserve(data[1].size());
            Parser::log("\t\t" + newList.name + " [" + std::to_string(data[1].size()) + " items]");
            for (const auto &listItem : data[1]) {
                newList.items.push_back(BytecodeCompiler::savedListItem(listItem, BytecodeCompiler::getReservedLiterals()));
            }
        }
    }

    // Sounds
    if (target.contains("sounds") && !target["sounds"].empty()) {
        Parser::log("\tSounds:");
        for (const auto &[id, data] : target["sounds"].items()) {
            Sound newSound;
            newSound.id = data["assetId"];
            newSound.name = data["name"];
            newSound.fullName = data["md5ext"];
            newSound.dataFormat = data["dataFormat"];
            newSound.sampleRate = data.value("rate", -1); // We don't actually use these values so -1 should be fine
            newSound.sampleCount = data.value("sampleCount", -1);
            newSprite->sounds.push_back(newSound);
            Parser::log("\t\t" + newSound.name);
        }
    }

    // Costumes
    if (target.contains("costumes") && !target["costumes"].empty()) {
        Parser::log("\tCostumes:");
        for (const auto &[id, data] : target["costumes"].items()) {
            Costume newCostume;
            newCostume.id = data["assetId"];
            if (data.contains("name")) {
                newCostume.name = data["name"];
            }
            if (data.contains("bitmapResolution")) {
                newCostume.bitmapResolution = data["bitmapResolution"].get<int>();
            } else newCostume.bitmapResolution = 1;
            if (data.contains("dataFormat")) {
                newCostume.dataFormat = data["dataFormat"];
                newCostume.isSVG = (newCostume.dataFormat == "svg" || newCostume.dataFormat == "SVG");
            }
            if (data.contains("md5ext")) {
                newCostume.fullName = data["md5ext"];
            } else if (!newCostume.id.empty() && data.contains("dataFormat")) {
                newCostume.fullName = newCostume.id + "." + data["dataFormat"].get<std::string>();
            }
            if (data.contains("rotationCenterX")) {
                newCostume.rotationCenterX = data["rotationCenterX"].get<double>();
                if (Scratch::bitmapHalfQuality && !newCostume.isSVG && newCostume.bitmapResolution == 2) newCostume.rotationCenterX /= 2;
            } else newCostume.rotationCenterX = -6767.6767; // will get changed once costume image is loaded
            if (data.contains("rotationCenterY")) {
                newCostume.rotationCenterY = data["rotationCenterY"].get<double>();
                if (Scratch::bitmapHalfQuality && !newCostume.isSVG && newCostume.bitmapResolution == 2) newCostume.rotationCenterY /= 2;
            } else newCostume.rotationCenterY = -6767.6767; // will get changed once costume image is loaded
            newSprite->costumeNameIndex.mutate().emplace(newCostume.name, newSprite->costumes.size());
            newSprite->costumes.push_back(newCostume);
            Parser::log("\t\t" + newCostume.name);
        }
    }

    // Broadcasts
    if (target.contains("broadcasts") && !target["broadcasts"].empty()) {
        for (const auto &[id, data] : target["broadcasts"].items()) {
            Broadcast newBroadcast;
            newBroadcast.id = id;
            newBroadcast.name = data;
            newSprite->broadcasts.mutate()[newBroadcast.id] = newBroadcast;
        }
    }

    std::vector<std::string> procedureCallBlocks;

    // Blocks
    size_t blockOrdinalBase = Scratch::blocks.size();
    if (target.contains("blocks") && !target["blocks"].empty()) {
        Parser::log("\tBlocks:");
        const sejson::Index blockIndex(target["blocks"]);

        std::vector<std::string> blockIds;
        blockIds.reserve(blockIndex.size());
        for (const auto &[key, value] : target["blocks"].items())
            blockIds.emplace_back(key);
        for (const std::string &id : blockIds) {
            if (!blockIndex.contains(id)) continue;
            const auto data = blockIndex[id];
            if (data.contains("opcode") && data["opcode"].get<std::string>() == "procedures_definition") {
                procedureCallBlocks.push_back(id);
                continue;
            }

            if (!data.contains("topLevel") || !data["topLevel"].get<bool>()) continue;
            if (!data.contains("opcode")) continue;

            std::string opcode = data["opcode"].get<std::string>();
            Block *newBlock = new Block();

            newBlock->opcode = opcode;
            if (newBlock->opcode == "event_whenthisspriteclicked" || newBlock->opcode == "event_whenstageclicked") {
                newSprite->shouldDoSpriteClick = true;
            }

            if (BlockExecutor::getHandlers().count(opcode) > 0) {
                newBlock->blockFunction = BlockExecutor::getHandlers()[opcode];
            } else {
                Parser::log("\t\t! Unknown opcode: " + opcode);
                newBlock->blockFunction = BlockExecutor::getHandlers()["coreExample_exampleOpcode"];
            }

            Parser::log("\t\t" + opcode);
            loadInputsSb3(*newBlock, newSprite, id, blockIndex, 2);
            loadFieldsSb3(*newBlock, id, blockIndex, 2);

            newBlock->bytecodeOrdinal = static_cast<uint32_t>(Scratch::blocks.size());
            Scratch::blocks.push_back(newBlock);
            newSprite->hats.mutate()[opcode].push_back(newBlock);

            if (!data.contains("next") || data["next"].is_null()) {
                Parser::log("\t\t\t! No next block");
            } else {
                std::string nextBlockKey = data["next"].get<std::string>();
                newBlock->nextBlock = loadBlockSb3(newSprite, nextBlockKey, blockIndex, nullptr, 2);
            }
            setSubstackSb3(newBlock);
        }

        std::unordered_set<std::string> definedProcedures;
        for (const std::string &id : procedureCallBlocks) {
            const auto data = blockIndex[id];

            if (!data.contains("inputs") || !data["inputs"].contains("custom_block") ||
                !data["inputs"]["custom_block"].is_array() || data["inputs"]["custom_block"].size() < 2) {
                Parser::log("\t\t! procedures_call without custom_block input");
                continue;
            }

            std::string prototypeId;
            if (data["inputs"]["custom_block"][1].is_string()) {
                prototypeId = data["inputs"]["custom_block"][1].get<std::string>();
            } else {
                Parser::log("\t\t! procedures_call prototype block ID is not a string");
                continue;
            }

            if (!blockIndex.contains(prototypeId)) {
                Parser::log("\t\t! procedures_call prototype block not found");
                continue;
            }

            const auto prototype = blockIndex[prototypeId];
            if (!prototype.contains("mutation")) {
                Parser::log("\t\t! procedures_call without mutation");
                continue;
            }
            std::string proccode = prototype["mutation"]["proccode"];

            if (!definedProcedures.insert(proccode).second) continue;

            if (newSprite->customHatBlock.find(proccode) == newSprite->customHatBlock.end()) {
                newSprite->customHatBlock[proccode] = new Block();
                Parser::log("\t\t! Unknown procedure: '" + proccode + "'");
            }
            Parser::log("\t\t! Procedure '" + proccode + "' found");
            Block *definitionBlock = newSprite->customHatBlock[proccode];
            definitionBlock->blockFunction = BlockExecutor::getHandlers()["procedures_prototype"];

            if (prototype["mutation"].contains("argumentnames") &&
                prototype["mutation"].contains("argumentids")) {

                const sejson::Doc parsedArgIds = sejson::Doc::parse(prototype["mutation"]["argumentids"].str());
                definitionBlock->mutableProcedure().argumentIDs = parsedArgIds.root().strings();

                const sejson::Doc parsedNames = sejson::Doc::parse(prototype["mutation"]["argumentnames"].str());
                definitionBlock->mutableProcedure().argumentNames = parsedNames.root().strings();
            }

            if (prototype["mutation"].contains("argumentdefaults")) {
                const sejson::Doc parsedAD = sejson::Doc::parse(prototype["mutation"]["argumentdefaults"].str());
                definitionBlock->mutableProcedure().argumentDefaults.clear();
                for (const auto &item : parsedAD.root())
                    definitionBlock->mutableProcedure().argumentDefaults.push_back(Value::fromJson(item));
            }
            if (prototype["mutation"].contains("warp")) {
                const auto &warp = prototype["mutation"]["warp"];
                definitionBlock->MyBlockWithoutScreenRefresh = (warp.is_string() && warp.get<std::string>() == "true") || (warp.is_boolean() && warp.get<bool>());
            } else {
                definitionBlock->MyBlockWithoutScreenRefresh = false;
            }

            if (data.contains("next") && !data["next"].is_null()) {
                std::string nextKey = data["next"].get<std::string>();
                definitionBlock->nextBlock = loadBlockSb3(newSprite, nextKey, blockIndex, nullptr, 2);
                Parser::log("\t\t! Procedure body loaded from: " + nextKey);
            }
            setSubstackSb3(definitionBlock);
        }
        for (Block *block : Scratch::blocks) {
            if (block->opcode == "procedures_call" && block->MyBlockDefinitionID != nullptr) {
                block->MyBlockWithoutScreenRefresh =
                    block->MyBlockDefinitionID->MyBlockWithoutScreenRefresh;
            }
        }

        resolveFieldReferencesSb3(newSprite, blockOrdinalBase);
        resolveVariableTypes(newSprite);
        if (Scratch::useBytecode) {
            // While a project loads the bytecode cache decides; a sprite added later is always compiled.
            if (useBytecodeCache) BytecodeCache::processSprite(newSprite, static_cast<uint32_t>(blockOrdinalBase), static_cast<uint32_t>(Scratch::blocks.size()));
            else compileBytecode(newSprite);
        }
        if (useBytecodeCache) BytecodeCache::captureSprite(newSprite, static_cast<uint32_t>(blockOrdinalBase), static_cast<uint32_t>(Scratch::blocks.size()));
        clearSpriteBlockOpcodes(newSprite);
    } else if (useBytecodeCache) {
        BytecodeCache::captureSprite(newSprite, static_cast<uint32_t>(blockOrdinalBase), static_cast<uint32_t>(Scratch::blocks.size()));
    }

    return newSprite;
}

void Parser::loadSpritesSb3(const sejson::Value &json) {
    Parser::logParsing = false; // ToDo: Activate it via Settings (Only if Logs in general are enabled)
    Parser::log("Loading sprites:");
    const sejson::Value &spritesData = json["targets"];
    int spriteAmount = spritesData.size();
    Scratch::sprites.reserve(spriteAmount);

    BytecodeCache::beginLoadSession();

    Image::clearProjectFonts();
    if (json.contains("customFonts") && json["customFonts"].is_array()) {
        for (const auto &font : json["customFonts"]) {
            if (font.value("system", false) || !font.contains("md5ext") || !font.contains("family")) continue;
            Image::registerProjectFont(font["family"].get<std::string>(), font["md5ext"].get<std::string>());
            BytecodeCache::noteProjectFont(font["family"].get<std::string>(), font["md5ext"].get<std::string>());
        }
    }

    if (Scratch::useBytecode) {
        std::unordered_set<std::string> assetNames;
        for (const auto &target : spritesData) {
            for (const char *kind : {"costumes", "sounds"}) {
                if (!target.contains(kind) || !target[kind].is_array()) continue;
                for (const auto &asset : target[kind]) {
                    if (asset.contains("name") && asset["name"].is_string()) assetNames.insert(asset["name"].get<std::string>());
                }
            }
        }
        BytecodeCompiler::setReservedLiterals(std::move(assetNames));
    }

    for (const auto &target : spritesData) {
        Sprite *newSprite = Parser::loadSpriteSb3(target, true);
        Scratch::sprites.push_back(newSprite);
        if (newSprite->isStage) Scratch::stageSprite = newSprite;
    }

    BytecodeCompiler::clearReservedLiterals();

#ifdef SE_BYTECODE_STATS
    logBytecodeAnalysis();
#endif

    Scratch::sortSprites();

    if (json.contains("monitors") && json["monitors"].is_array()) {
        Parser::log("Loading monitors:");
        for (const auto &monitor : json["monitors"]) { // "monitor" is any variable shown on screen
            Monitor newMonitor;

            if (monitor.contains("id") && !monitor["id"].is_null())
                newMonitor.id = monitor.at("id").get<std::string>();

            if (monitor.contains("mode") && !monitor["mode"].is_null())
                newMonitor.mode = monitor.at("mode").get<std::string>();

            if (monitor.contains("opcode") && !monitor["opcode"].is_null())
                newMonitor.opcode = monitor.at("opcode").get<std::string>();

            if (monitor.contains("params") && monitor["params"].is_object()) {
                for (const auto &[paramKey, paramValue] : monitor["params"].items()) {
                    std::string key(paramKey);
                    std::string value = paramValue.dump();
                    newMonitor.parameters[key] = value;
                }
            }

            if (monitor.contains("spriteName") && monitor["spriteName"].is_string())
                newMonitor.spriteName = monitor.at("spriteName").get<std::string>();
            else
                newMonitor.spriteName = "";

            if (monitor.contains("value") && !monitor["value"].is_null())
                newMonitor.value = Value(Math::removeQuotations(monitor.at("value").dump()));

            if (monitor.contains("x") && !monitor["x"].is_null())
                newMonitor.x = monitor.at("x").get<int>();

            if (monitor.contains("y") && !monitor["y"].is_null())
                newMonitor.y = monitor.at("y").get<int>();

            if (monitor.contains("width") && !(monitor["width"].is_null() || monitor.at("width").get<int>() == 0))
                newMonitor.width = monitor.at("width").get<int>();
            else
                newMonitor.width = 110;

            if (monitor.contains("height") && !(monitor["height"].is_null() || monitor.at("height").get<int>() == 0))
                newMonitor.height = monitor.at("height").get<int>();
            else
                newMonitor.height = 200;

            if (monitor.contains("visible") && !monitor["visible"].is_null())
                newMonitor.visible = monitor.at("visible").get<bool>();

            if (monitor.contains("isDiscrete") && !monitor["isDiscrete"].is_null())
                newMonitor.isDiscrete = monitor.at("isDiscrete").get<bool>();

            if (monitor.contains("sliderMin") && !monitor["sliderMin"].is_null())
                newMonitor.sliderMin = monitor.at("sliderMin").get<double>();

            if (monitor.contains("sliderMax") && !monitor["sliderMax"].is_null())
                newMonitor.sliderMax = monitor.at("sliderMax").get<double>();

            Render::monitors.emplace(newMonitor.id, newMonitor);
        }

#ifdef __XBOX__
        Unzip::setLoadingState(TranslationManager::getTranslation("ui.loading.sprites"));
#else
        Unzip::setLoadingState(TranslationManager::getTranslation("ui.loading.sprites"));
#endif

        Input::applyControls(Unzip::filePath + ".json");
        Parser::log("Loaded " + std::to_string(Scratch::sprites.size()) + " sprites.");
    }

    BytecodeCache::endLoadSession();
}

void Parser::loadAdvancedProjectSettingsSb3(const sejson::Value &json) {
    GamepadConfig::clear();
    if (!json.contains("comments")) return;

    sejson::Doc configDoc;
    std::string twconfigText;
    std::string gamepadText;

    for (const auto &[id, data] : json["comments"].items()) {
        if (!data["text"].is_string()) continue;
        if (gamepadText.empty() && GamepadConfig::isGamepadComment(data["text"].get<std::string>())) {
            if (GamepadConfig::parseComment(data["text"].get<std::string>())) gamepadText = data["text"].get<std::string>();
        }

        std::size_t settingsFind = data["text"].get<std::string>().find("_twconfig_");
        if (settingsFind == std::string::npos) continue;

        std::string text = data["text"].get<std::string>();
        std::size_t json_start = text.find('{');
        if (json_start == std::string::npos) continue;

        // Brace counting für JSON-Ende
        int braceCount = 0;
        std::size_t json_end = json_start;
        bool in_string = false;

        for (; json_end < text.size(); ++json_end) {
            char c = text[json_end];

            if (c == '"' && (json_end == 0 || text[json_end - 1] != '\\')) {
                in_string = !in_string;
            }

            if (!in_string) {
                if (c == '{') braceCount++;
                else if (c == '}') braceCount--;

                if (braceCount == 0) {
                    json_end++;
                    break;
                }
            }
        }

        if (braceCount != 0) continue;

        std::string json_str = text.substr(json_start, json_end - json_start);

        // Replace inifity with null, since the json cant handle infinity
        std::string cleaned_json = json_str;
        std::size_t inf_pos;
        while ((inf_pos = cleaned_json.find("Infinity")) != std::string::npos) {
            cleaned_json.replace(inf_pos, 8, "1e9");
        }

        sejson::Doc parsed = sejson::Doc::parse(cleaned_json);
        if (parsed) {
            configDoc = std::move(parsed);
            twconfigText = text;
            break;
        }
    }

    if (!twconfigText.empty() || !gamepadText.empty()) {
        std::string cached = twconfigText;
        if (!gamepadText.empty() && gamepadText != twconfigText) cached += (cached.empty() ? "" : "\n") + gamepadText;
        BytecodeCache::noteStageConfig(cached);
    }
    const sejson::Value config = configDoc.root();
    // set advanced project settings properties
    bool infClones = false;
    if (!config.is_null()) {

        Scratch::FPS = config.value("framerate", 30);
        if (Scratch::FPS == 0) { // 0 FPS enables V-Sync
            Scratch::FPS = 999;
        }

        Scratch::turbo = config.value("turbo", false);
        Scratch::interpolation = config.value("interpolation", false);
        Scratch::hqpen = config.value("hq", false);
        Scratch::projectWidth = config.value("width", 480);
        Scratch::projectHeight = config.value("height", 360);

        const sejson::Value runtimeOptions = config["runtimeOptions"];
        if (runtimeOptions.is_object()) {
            Scratch::fencing = runtimeOptions.value("fencing", true);
            Scratch::miscellaneousLimits = runtimeOptions.value("miscLimits", true);
            infClones = runtimeOptions.contains("maxClones") && !runtimeOptions["maxClones"].is_null();
        }
    }
    Render::updateVsync();

    if (Render::currentRenderer == Renderers::Citro2D || Render::currentRenderer == Renderers::GX2) {
        if (Scratch::projectWidth == 400 && Scratch::projectHeight == 480)
            Render::renderMode = Render::BOTH_SCREENS;
        else if (Scratch::projectWidth == 320 && Scratch::projectHeight == 240)
            Render::renderMode = Render::BOTTOM_SCREEN_ONLY;
        else {
            auto bottomScreen = Unzip::getSetting("bottomScreen");
            if (!bottomScreen.is_null() && bottomScreen.get<bool>())
                Render::renderMode = Render::BOTTOM_SCREEN_ONLY;
            else
                Render::renderMode = Render::TOP_SCREEN_ONLY;
        }
    } else if (Render::currentRenderer == Renderers::GL2D) {
        auto bottomScreen = Unzip::getSetting("bottomScreen");
        if (!bottomScreen.is_null() && bottomScreen.get<bool>())
            Render::renderMode = Render::BOTTOM_SCREEN_ONLY;
        else
            Render::renderMode = Render::TOP_SCREEN_ONLY;
    } else {
        Render::renderMode = Render::TOP_SCREEN_ONLY;
    }

#ifdef __PLAYDATE__
    {
        const auto ditherMode = Unzip::getSetting("ditherMode");
        const auto ditherLevel = Unzip::getSetting("ditherLevel");
        PlaydateGfx::setProjectDither(PlaydateGfx::parseDither(ditherMode.is_string() ? ditherMode.get<std::string>() : "", ditherLevel.is_string() ? ditherLevel.get<std::string>() : ""));
    }
#endif

    auto accuratePen = Unzip::getSetting("accuratePen");
    if (!accuratePen.is_null()) {
        Scratch::accuratePen = accuratePen.get<bool>();
    } else {
        if (Render::currentRenderer == Renderers::SDL2 || Render::currentRenderer == Renderers::VFlash || Render::currentRenderer == Renderers::SDL3 || Render::currentRenderer == Renderers::Xbox) Scratch::accuratePen = true;
        else Scratch::accuratePen = false;
    }

    auto accurateCollision = Unzip::getSetting("accurateCollision");
    if (accurateCollision.is_null()) {
        if (Render::currentRenderer == Renderers::GL2D || Render::currentRenderer == Renderers::VFlash || Render::currentRenderer == Renderers::Playdate) {
            Scratch::accurateCollision = false;
        } else Scratch::accurateCollision = true;
    } else Scratch::accurateCollision = accurateCollision.get<bool>();

    auto textureQuality = Unzip::getSetting("textureQuality");
    const std::string quality = textureQuality.is_null() ? Scratch::defaultTextureQuality : textureQuality.get<std::string>();
    if (quality == "Low") {
        Scratch::textureQuality = 0;
        Scratch::bitmapHalfQuality = true;
    } else if (quality == "Medium") {
        Scratch::textureQuality = 1;
        Scratch::bitmapHalfQuality = false;
    } else {
        Scratch::textureQuality = 2;
        Scratch::bitmapHalfQuality = false;
    }

    auto imageCache = Unzip::getSetting("imageCache");
    if (imageCache.is_null()) {
        Scratch::imageCache = true;
    } else Scratch::imageCache = imageCache.get<bool>();

    auto highQualitySvgs = Unzip::getSetting("highQualitySvgs");
    if (highQualitySvgs.is_null()) {
        Scratch::highQualitySvgs = Render::currentRenderer != Renderers::Playdate && Render::currentRenderer != Renderers::GL2D;
    } else Scratch::highQualitySvgs = highQualitySvgs.get<bool>();

    auto debugVars = Unzip::getSetting("debugVars");
    if (!debugVars.is_null() && debugVars.get<bool>())
        Scratch::debugVars = true;
    else Scratch::debugVars = false;

    auto withoutScreenRefreshLimit = Unzip::getSetting("warpTimer");
    if (!withoutScreenRefreshLimit.is_null() && withoutScreenRefreshLimit.is_boolean())
        Scratch::warpTimer = withoutScreenRefreshLimit.get<bool>();
    else Scratch::warpTimer = true;

    const auto mouseMode = Unzip::getSetting("mouseMode");
    GamepadConfig::setMouseModeEnabled(mouseMode.is_null() || !mouseMode.is_boolean() || mouseMode.get<bool>());

    if (infClones) Scratch::maxClones = std::numeric_limits<int>::max();
    else Scratch::maxClones = 300;
}

void Parser::loadInputsSb3(Block &block, Sprite *newSprite, const std::string &blockKey, const sejson::Index &blockDatas, int indent) {
    const auto blockData = blockDatas[blockKey];
    if (!blockData.contains("inputs") || blockData["inputs"].empty()) return;

    std::string indentStr(indent, '\t');

    const auto &removeBlock = [](Block *block) {
        if (Scratch::blocks.back() == block) Scratch::blocks.pop_back();
        else Scratch::blocks.erase(std::remove(Scratch::blocks.begin(), Scratch::blocks.end(), block), Scratch::blocks.end());
        delete block;
    };

    block.inputs.reserve(blockData["inputs"].size());
    block.inputMap.reserve(blockData["inputs"].size());
    for (const auto &[inputNameView, data] : blockData["inputs"].items()) {
        const std::string inputName(inputNameView);
        const int type = data[0].get<int>();
        const auto inputValue = data[1];

        if (type == 1) {
            if (inputValue.is_array() || block.opcode == "procedures_definition") {
                block.inputs.push_back({inputName, ParsedInput(Value::fromJson(sb3InputPrimitive(inputValue)))});
                block.inputMap[inputName] = &block.inputs.back().second;
                if (inputValue.is_array() && inputValue.size() > 1) {
                    std::string valueStr;
                    if (inputValue[1].is_string()) {
                        valueStr = inputValue[1].get<std::string>();
                    } else if (inputValue[1].is_number()) {
                        valueStr = std::to_string(inputValue[1].get<double>());
                    } else {
                        valueStr = inputValue[1].dump();
                    }
                    Parser::log(indentStr + "\t" + inputName + ": " + valueStr);
                }
            } else {
                if (inputValue.is_string() && blockDatas.contains(inputValue.get<std::string>()) && blockDatas[inputValue.get<std::string>()].contains("opcode")) {
                    Parser::log(indentStr + "\t" + inputName + ":");
                    Block *newBlock = loadBlockSb3(newSprite, inputValue.get<std::string>(), blockDatas, &block, indent + 2);

                    // Check shadow block
                    const auto &it = getShadowBlocks().find(newBlock->opcode);
                    if (it != getShadowBlocks().end()) {
                        block.inputs.push_back({inputName, ParsedInput(Value(shadowFieldValue(*newBlock, it->second)))});
                        block.inputMap[inputName] = &block.inputs.back().second;
                        removeBlock(newBlock);
                        continue;
                    }

                    block.inputs.push_back({inputName, ParsedInput(newBlock)});
                    block.inputMap[inputName] = &block.inputs.back().second;
                }
            }
        } else if (type == 2 || type == 3) {
            const bool variableReference = inputValue.is_array() && inputValue.size() > 2 && inputValue[0].is_number_integer() && (inputValue[0].get<int>() == 12 || inputValue[0].get<int>() == 13) && inputValue[1].is_string() && inputValue[2].is_string();
            if (inputValue.is_array() && !variableReference) {
                block.inputs.push_back({inputName, ParsedInput(Value::fromJson(sb3InputPrimitive(inputValue)))});
                block.inputMap[inputName] = &block.inputs.back().second;
            } else if (variableReference) {
                const bool listReference = inputValue[0].get<int>() == 13;
                block.inputs.push_back({inputName, ParsedInput(resolveReferenceSb3(newSprite, inputValue[2].get<std::string>(), inputValue[1].get<std::string>(), listReference))});
                block.inputMap[inputName] = &block.inputs.back().second;
                if (listReference) block.inputs.back().second.list = true;
                Parser::log(indentStr + "\t" + inputName + ": var[" + inputValue[1].get<std::string>() + "]");
            } else {
                if (inputValue.is_string() && blockDatas.contains(inputValue.get<std::string>()) && blockDatas[inputValue.get<std::string>()].contains("opcode")) {
                    Parser::log(indentStr + "\t" + inputName + ":");
                    Block *newBlock = loadBlockSb3(newSprite, inputValue.get<std::string>(), blockDatas, &block, indent + 2);

                    // Check shadow block
                    const auto &it = getShadowBlocks().find(newBlock->opcode);
                    if (it != getShadowBlocks().end()) {
                        block.inputs.push_back({inputName, ParsedInput(Value(shadowFieldValue(*newBlock, it->second)))});
                        block.inputMap[inputName] = &block.inputs.back().second;
                        removeBlock(newBlock);
                        continue;
                    }

                    // Constant folding :)
#define CHECK_NUM_CONSTANT_FOLDING(OPCODE, OPERATOR)                                                                                \
    if (newBlock->opcode == #OPCODE) {                                                                                              \
        const ParsedInput *num1 = Scratch::getInput(newBlock, "NUM1");                                                              \
        const ParsedInput *num2 = Scratch::getInput(newBlock, "NUM2");                                                              \
        if (num1 && num2 && num1->inputType == ParsedInput::InputType::VALUE && num2->inputType == ParsedInput::InputType::VALUE) { \
            block.inputs.push_back({inputName, ParsedInput(num1->value OPERATOR num2->value)});                                     \
            block.inputMap[inputName] = &block.inputs.back().second;                                                                \
            removeBlock(newBlock);                                                                                                  \
            continue;                                                                                                               \
        }                                                                                                                           \
    }

                    CHECK_NUM_CONSTANT_FOLDING(operator_add, +)
                    CHECK_NUM_CONSTANT_FOLDING(operator_multiply, *)
                    CHECK_NUM_CONSTANT_FOLDING(operator_divide, /)
                    CHECK_NUM_CONSTANT_FOLDING(operator_subtract, -)
                    block.inputs.push_back({inputName, ParsedInput(newBlock)});
                    block.inputMap[inputName] = &block.inputs.back().second;
                }
            }
        }
    }
}

void Parser::loadFieldsSb3(Block &block, const std::string &blockKey, const sejson::Index &blockDatas, int indent) {
    const auto blockData = blockDatas[blockKey];
    if (!blockData.contains("fields") || blockData["fields"].empty()) return;

    std::string indentStr(indent, '\t');

    block.fields.reserve(blockData["fields"].size());
    block.fieldMap.reserve(blockData["fields"].size());
    for (const auto &[nameView, field] : blockData["fields"].items()) {
        const std::string name(nameView);
        ParsedField parsedField;
        if (field.is_array() && !field.empty()) {
            parsedField.value = field[0].get<std::string>();

            if (field.size() > 1 && !field[1].is_null()) {
                parsedField.id = field[1].get<std::string>();
                Parser::log(indentStr + "\t" + name + ": " + parsedField.value + " [" + parsedField.id + "]");
            } else {
                Parser::log(indentStr + "\t" + name + ": " + parsedField.value);
            }
        }
        block.fields.push_back({name, parsedField});
        block.fieldMap[name] = &block.fields.back().second;
    }
}

void Parser::resolveVariableTypes(Sprite *sprite) {
    std::vector<Block *> setVarBlocks;
    for (Block *block : Scratch::blocks) {
        if (block->opcode == "data_setvariableto" || block->opcode == "data_changevariableby") {
            setVarBlocks.push_back(block);
        }
    }

    const auto toValue = [](const Variable &v) -> Value {
        return std::visit([](auto &&arg) -> Value {
            using T = std::decay_t<decltype(arg)>;
            if constexpr (std::is_same_v<T, Value>) return arg;
            else return Value(arg);
        },
                          v.value);
    };

    bool changed = true;
    while (changed) {
        changed = false;

        for (Block *block : setVarBlocks) {
            if (block->opcode == "data_changevariableby") {
                const auto &varId = Scratch::getFieldId(*block, "VARIABLE");
                Variable *var = BlockExecutor::getVariable(varId, sprite);
                if (var != nullptr && !std::holds_alternative<Value>(var->value)) {
                    if (!std::holds_alternative<double>(var->value)) {
                        var->value = toValue(*var);
                        changed = true;
                    }
                }
                continue;
            }

            const auto &varId = Scratch::getFieldId(*block, "VARIABLE");
            Variable *var = BlockExecutor::getVariable(varId, sprite);
            if (!var || std::holds_alternative<Value>(var->value)) continue;

            const auto it = block->inputMap.find("VALUE");
            if (it == block->inputMap.end()) continue;

            const auto &input = it->second;
            bool shouldDemote = false;

            switch (input->inputType) {
            case ParsedInput::VALUE:
                if (std::holds_alternative<double>(var->value) && !input->value.isDouble()) shouldDemote = true;
                else if (std::holds_alternative<std::shared_ptr<const std::string>>(var->value) && !input->value.isString()) shouldDemote = true;
                else if (std::holds_alternative<bool>(var->value) && !input->value.isBoolean()) shouldDemote = true;
                break;

            case ParsedInput::VARIABLE: {
                Variable *srcVar = BlockExecutor::getVariable(input->variableId, sprite);
                if (!srcVar) {
                    shouldDemote = true;
                } else if (std::holds_alternative<Value>(srcVar->value)) {
                    shouldDemote = true;
                } else if (var->value.index() != srcVar->value.index()) {
                    shouldDemote = true;
                }
                break;
            }

            case ParsedInput::BLOCK:
                switch (input->block->blockFunction.type) {
                case Type::Number:
                    if (!std::holds_alternative<double>(var->value) || BytecodeCompiler::mayProduceNaN(input->block)) shouldDemote = true;
                    break;
                case Type::String:
                    if (!std::holds_alternative<std::shared_ptr<const std::string>>(var->value)) shouldDemote = true;
                    break;
                case Type::Boolean:
                    if (!std::holds_alternative<bool>(var->value)) shouldDemote = true;
                    break;
                default:
                    shouldDemote = true;
                    break;
                }
                break;
            }

            if (shouldDemote) {
                var->value = toValue(*var);
                changed = true;
            }
        }
    }
}

Block *Parser::loadBlockSb3(Sprite *newSprite, const std::string &id, const sejson::Index &blockDatas, Block *parentBlock, int indent) {
    if (!blockDatas.contains(id)) return parentBlock;
    if (!blockDatas[id].contains("opcode")) return parentBlock;

    Block *firstBlock = nullptr;
    Block *currentBlock = nullptr;
    std::string currentId = id;

    while (true) {
        if (!blockDatas.contains(currentId) || !blockDatas[currentId].contains("opcode")) {
            if (currentBlock) {
                currentBlock->nextBlock = parentBlock;
            }
            break;
        }

        Block *newBlock = new Block();
        if (!firstBlock) firstBlock = newBlock;

        const sejson::Value &blockData = blockDatas[currentId];
        newBlock->opcode = blockData["opcode"].get<std::string>();

        std::string indentStr(indent, '\t');
        Parser::log(indentStr + newBlock->opcode);

        if (newBlock->opcode == "event_whenthisspriteclicked" || newBlock->opcode == "event_whenstageclicked") {
            newSprite->shouldDoSpriteClick = true;
        }

        loadInputsSb3(*newBlock, newSprite, currentId, blockDatas, indent);
        loadFieldsSb3(*newBlock, currentId, blockDatas, indent);

        if (BlockExecutor::getHandlers().count(newBlock->opcode) > 0) {
            newBlock->blockFunction = BlockExecutor::getHandlers()[newBlock->opcode];
        } else {
            Parser::log(indentStr + "No handler found for opcode: " + newBlock->opcode);
            newBlock->blockFunction = BlockExecutor::getHandlers()["coreExample_exampleOpcode"];
        }

        if (newBlock->opcode == "procedures_call") {
            if (blockData.contains("mutation") && blockData.is_object() &&
                blockData["mutation"].contains("tagName") &&
                blockData["mutation"]["tagName"].get<std::string>() == "mutation") {

                const sejson::Doc parsedArgIds = sejson::Doc::parse(blockData["mutation"]["argumentids"].str());
                newBlock->mutableProcedure().argumentIDs = parsedArgIds.root().strings();

                if (blockData["mutation"].contains("proccode")) {
                    Parser::log(indentStr + "\tproccode: " + blockData["mutation"]["proccode"].get<std::string>());
                }

                if (!newBlock->procedure().argumentIDs.empty()) {
                    Parser::log(indentStr + "\targuments: " + std::to_string(newBlock->procedure().argumentIDs.size()));
                }
                std::string procode = blockData["mutation"]["proccode"];

                if (procode == "​​log​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_log"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_log";
                } else if (procode == "​​warn​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_warn"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_warn";
                } else if (procode == "​​error​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_error"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_error";
                } else if (procode == "​​breakpoint​​") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_breakpoint"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_breakpoint";
                } else if (procode == "​​start timer​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_startTimer"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_startTimer";
                } else if (procode == "​​stop timer​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["debugger_stopTimer"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "debugger_stopTimer";
                } else if (procode == "​​open​​ %s .sb3") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["sceneManager_openSB3"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "sceneManager_openSB3";
                } else if (procode == "​​open​​ %s .sb3 with data %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["sceneManager_openSB3withData"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "sceneManager_openSB3withData";
                } else if (procode == "​​exit project​​ %s") {
                    newBlock->blockFunction = BlockExecutor::getHandlers()["SE_exitProject"];
                    newBlock->mutableProcedure().bytecodeCallOpcode = "SE_exitProject";
                } else {
                    if (newSprite->customHatBlock.count(procode) == 0) {
                        Block *placeholder = new Block();
                        placeholder->blockFunction = BlockExecutor::getHandlers()["coreExample_exampleOpcode"];
                        newSprite->customHatBlock[procode] = placeholder;
                    }
                    newBlock->MyBlockDefinitionID = newSprite->customHatBlock[procode];
                }
            }
        }

        if (newBlock->opcode == "argument_reporter_boolean") {
            std::string name = Scratch::getFieldValue(*newBlock, "VALUE");
            if (name == "is Scratch Everywhere!?") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_isScratchEverywhere"];
            if (name == "is New 3DS?") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_isNew3DS"];
            if (name == "is DSi?") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_isDSi"];
            if (name == "is compiled?") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_isCompiled"];
        } else if (newBlock->opcode == "argument_reporter_string_number") {
            std::string name = Scratch::getFieldValue(*newBlock, "VALUE");
            if (name == "Scratch Everywhere! platform") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_platform"];
            if (name == "Scratch Everywhere! controller") newBlock->blockFunction = BlockExecutor::getHandlers()["SE_controller"];

            if (name == "​​received data​​") newBlock->blockFunction = BlockExecutor::getHandlers()["sceneManager_receivedData"];
        }

        newBlock->bytecodeOrdinal = static_cast<uint32_t>(Scratch::blocks.size());
        Scratch::blocks.push_back(newBlock);

        if (currentBlock) {
            currentBlock->nextBlock = newBlock;
        }
        currentBlock = newBlock;

        std::string nextId;
        bool hasNext = false;
        if (blockData.contains("next") && !blockData["next"].is_null()) {
            nextId = blockData["next"].get<std::string>();
            hasNext = true;
        }

        if (blockDatas[currentId].contains("shadow") && blockDatas[currentId]["shadow"].get<bool>()) {
            newBlock->shadow = true;
        }

        if (hasNext) {
            currentId = nextId;
        } else {
            newBlock->isEndBlock = true;
            newBlock->nextBlock = parentBlock;
            break;
        }
    }
    return firstBlock;
}

void Parser::setSubstackSb3(Block *startBlock, Block *stopBlock) {
    Block *current = startBlock;

    while (current != nullptr && current != stopBlock) {

        bool isIf = (current->opcode == "control_if" || current->opcode == "control_if_else" ||
                     current->opcode == "control_all_at_once"); // shhh this block is 100% an if, trust me bro

        std::vector<std::string> substacks = {"SUBSTACK", "SUBSTACK2"};
        bool isExtensionBranchBlock = false;
        const auto &branchBlocks = getBranchBlocks();
        if (const auto branchInfo = branchBlocks.find(current->opcode); branchInfo != branchBlocks.end()) {
            isExtensionBranchBlock = true;
            substacks.clear();
            for (int branch = 1; branch <= branchInfo->second; branch++)
                substacks.push_back(branch == 1 ? "SUBSTACK" : "SUBSTACK" + std::to_string(branch));
        }
        for (const std::string &stackName : substacks) {

            Block *firstSubBlock = nullptr;
            for (auto &[name, input] : current->inputs) {
                if (input.block != nullptr && name == stackName) {
                    firstSubBlock = input.block;
                    break;
                }
            }
            if (firstSubBlock == nullptr) continue;

            Block *sub = firstSubBlock;

            // go to end of substack
            while (sub->nextBlock != nullptr && sub->nextBlock != current) {
                sub = sub->nextBlock;
            }

            if (isIf) {
                // go to the block after the if block
                if (sub->nextBlock == current) {
                    sub->nextBlock = current->nextBlock;
                    sub->isEndBlock = current->isEndBlock;
                }
                setSubstackSb3(firstSubBlock, current->nextBlock);
            } else {
                setSubstackSb3(firstSubBlock, current);
                if (isExtensionBranchBlock) sub->isEndBlock = false;
            }
        }

        if (current->isEndBlock) break;
        current = current->nextBlock;
    }
}

static void clearBlockOpcodes(Block *startBlock, Block *stopBlock = nullptr) {
    Block *current = startBlock;

    while (current != nullptr && current != stopBlock) {
        bool isIf = (current->opcode == "control_if" || current->opcode == "control_if_else" ||
                     current->opcode == "control_all_at_once");

        for (const std::string &stackName : {"SUBSTACK", "SUBSTACK2"}) {
            Block *firstSubBlock = nullptr;
            for (auto &[name, input] : current->inputs) {
                if (input.block != nullptr && name == stackName) {
                    firstSubBlock = input.block;
                    break;
                }
            }
            if (firstSubBlock != nullptr) clearBlockOpcodes(firstSubBlock, isIf ? current->nextBlock : current);
        }

        bool wasEndBlock = current->isEndBlock;
        if (!current->shadow) current->opcode.clear();
        if (wasEndBlock) break;
        current = current->nextBlock;
    }
}

void Parser::clearSpriteBlockOpcodes(Sprite *sprite) {
    for (const auto &[opcode, hatBlocks] : sprite->hats) {
        for (Block *hat : hatBlocks) {
            if (hat != nullptr) clearBlockOpcodes(hat);
        }
    }
    for (const auto &[proccode, definitionBlock] : sprite->customHatBlock) {
        if (definitionBlock != nullptr) clearBlockOpcodes(definitionBlock);
    }
}

namespace {
class Sb3Loader : public ZipProjectLoader {
  public:
    Sb3Loader() : ZipProjectLoader(ProjectFormat::SB3) {}
};
} // namespace

std::unique_ptr<ProjectLoader> createSb3Loader() {
    return std::make_unique<Sb3Loader>();
}
