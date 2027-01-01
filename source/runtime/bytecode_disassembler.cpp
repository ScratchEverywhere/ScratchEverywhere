#include "bytecode_disassembler.hpp"
#include "types.hpp"
#include <sstream>

namespace BytecodeDisassembler {

namespace {

std::string indexOrDash(BytecodeIndex idx) {
    if (idx == invalidBytecodeIndex) return "-";
    return std::to_string(idx);
}

std::string stringAt(const BytecodeChunk &chunk, BytecodeIndex idx) {
    if (idx == invalidBytecodeIndex || idx >= chunk.strings.size()) return "<?>";
    return chunk.strings[idx];
}

std::string opcodeNameForSlot(const BytecodeChunk &chunk, BytecodeIndex slot) {
    if (slot == invalidBytecodeIndex || slot >= chunk.opcodeSlots.size()) return "<?>";
    return stringAt(chunk, chunk.opcodeSlots[slot]);
}

std::string variableNameForSlot(const BytecodeChunk &chunk, BytecodeIndex slot) {
    if (slot == invalidBytecodeIndex || slot >= chunk.variableSlots.size()) return "<?>";
    return stringAt(chunk, chunk.variableSlots[slot]);
}

std::string listNameForSlot(const BytecodeChunk &chunk, BytecodeIndex slot) {
    if (slot == invalidBytecodeIndex || slot >= chunk.listSlots.size()) return "<?>";
    return stringAt(chunk, chunk.listSlots[slot]);
}

std::string escapeTargetForSlot(const BytecodeLinkTable *link, BytecodeIndex slot) {
    if (link == nullptr || slot == invalidBytecodeIndex || slot >= link->escapeBlocks.size()) {
        return "escapeBlocks[" + std::to_string(slot) + "]";
    }
    Block *block = link->escapeBlocks[slot];
    if (block == nullptr) return "escapeBlocks[" + std::to_string(slot) + "] (null)";
    return block->opcode + " (escapeBlocks[" + std::to_string(slot) + "])";
}

const char *mathOpName(BytecodeMathOp op) {
    switch (op) {
    case BytecodeMathOp::Abs:
        return "abs";
    case BytecodeMathOp::Floor:
        return "floor";
    case BytecodeMathOp::Ceiling:
        return "ceiling";
    case BytecodeMathOp::Sqrt:
        return "sqrt";
    case BytecodeMathOp::Sin:
        return "sin";
    case BytecodeMathOp::Cos:
        return "cos";
    case BytecodeMathOp::Tan:
        return "tan";
    case BytecodeMathOp::Asin:
        return "asin";
    case BytecodeMathOp::Acos:
        return "acos";
    case BytecodeMathOp::Atan:
        return "atan";
    case BytecodeMathOp::Ln:
        return "ln";
    case BytecodeMathOp::Log:
        return "log";
    case BytecodeMathOp::Exp:
        return "e ^";
    case BytecodeMathOp::Pow10:
        return "10 ^";
    case BytecodeMathOp::NanToZero:
        return "nan to zero";
    }
    return "<unknown mathop>";
}

const char *effectName(BytecodeEffect effect) {
    switch (effect) {
    case BytecodeEffect::Color:
        return "color";
    case BytecodeEffect::Fisheye:
        return "fisheye";
    case BytecodeEffect::Whirl:
        return "whirl";
    case BytecodeEffect::Pixelate:
        return "pixelate";
    case BytecodeEffect::Mosaic:
        return "mosaic";
    case BytecodeEffect::Brightness:
        return "brightness";
    case BytecodeEffect::Ghost:
        return "ghost";
    }
    return "<unknown effect>";
}

const char *mnemonic(BytecodeOp op) {
    switch (op) {
    case BytecodeOp::Nop:
        return "Nop";
    case BytecodeOp::PushConstNumber:
        return "PushConstNumber";
    case BytecodeOp::PushConstString:
        return "PushConstString";
    case BytecodeOp::PushConstBoolean:
        return "PushConstBoolean";
    case BytecodeOp::PushConstColor:
        return "PushConstColor";
    case BytecodeOp::PushConstValue:
        return "PushConstValue";
    case BytecodeOp::PushVarNumber:
        return "PushVarNumber";
    case BytecodeOp::PushVarString:
        return "PushVarString";
    case BytecodeOp::PushVarBoolean:
        return "PushVarBoolean";
    case BytecodeOp::PushVarColor:
        return "PushVarColor";
    case BytecodeOp::PushVarValue:
        return "PushVarValue";
    case BytecodeOp::PushList:
        return "PushList";
    case BytecodeOp::PushArg:
        return "PushArg";
    case BytecodeOp::StoreVarNumber:
        return "StoreVarNumber";
    case BytecodeOp::StoreVarString:
        return "StoreVarString";
    case BytecodeOp::StoreVarBoolean:
        return "StoreVarBoolean";
    case BytecodeOp::StoreVarColor:
        return "StoreVarColor";
    case BytecodeOp::StoreVarValue:
        return "StoreVarValue";
    case BytecodeOp::AppendVarString:
        return "AppendVarString";
    case BytecodeOp::ChangeVarNumber:
        return "ChangeVarNumber";
    case BytecodeOp::AddToList:
        return "AddToList";
    case BytecodeOp::DeleteFromList:
        return "DeleteFromList";
    case BytecodeOp::DeleteAllOfList:
        return "DeleteAllOfList";
    case BytecodeOp::InsertInList:
        return "InsertInList";
    case BytecodeOp::InsertThenDelete:
        return "InsertThenDelete";
    case BytecodeOp::ReplaceInList:
        return "ReplaceInList";
    case BytecodeOp::ItemOfList:
        return "ItemOfList";
    case BytecodeOp::ItemNumOfList:
        return "ItemNumOfList";
    case BytecodeOp::LengthOfList:
        return "LengthOfList";
    case BytecodeOp::ListContainsItem:
        return "ListContainsItem";
    case BytecodeOp::ShowListMonitor:
        return "ShowListMonitor";
    case BytecodeOp::HideListMonitor:
        return "HideListMonitor";
    case BytecodeOp::ShowVariableMonitor:
        return "ShowVariableMonitor";
    case BytecodeOp::HideVariableMonitor:
        return "HideVariableMonitor";
    case BytecodeOp::CallNative:
        return "CallNative";
    case BytecodeOp::CallNativeNumber:
        return "CallNativeNumber";
    case BytecodeOp::CallNativeString:
        return "CallNativeString";
    case BytecodeOp::CallNativeBoolean:
        return "CallNativeBoolean";
    case BytecodeOp::CallNativeColor:
        return "CallNativeColor";
    case BytecodeOp::CallNativeValue:
        return "CallNativeValue";
    case BytecodeOp::CallNativeBlocking:
        return "CallNativeBlocking";
    case BytecodeOp::CallNativeBlockingValue:
        return "CallNativeBlockingValue";
    case BytecodeOp::CallProcedure:
        return "CallProcedure";
    case BytecodeOp::CallProcedureValue:
        return "CallProcedureValue";
    case BytecodeOp::Return:
        return "Return";
    case BytecodeOp::CallLegacyReporter:
        return "CallLegacyReporter";
    case BytecodeOp::CallLegacyStatement:
        return "CallLegacyStatement";
    case BytecodeOp::EscapeToLegacyThread:
        return "EscapeToLegacyThread";
    case BytecodeOp::ConvertNumberToValue:
        return "ConvertNumberToValue";
    case BytecodeOp::ConvertStringToValue:
        return "ConvertStringToValue";
    case BytecodeOp::ConvertBooleanToValue:
        return "ConvertBooleanToValue";
    case BytecodeOp::ConvertColorToValue:
        return "ConvertColorToValue";
    case BytecodeOp::ConvertValueToNumber:
        return "ConvertValueToNumber";
    case BytecodeOp::ConvertValueToString:
        return "ConvertValueToString";
    case BytecodeOp::ConvertValueToBoolean:
        return "ConvertValueToBoolean";
    case BytecodeOp::ConvertValueToColor:
        return "ConvertValueToColor";
    case BytecodeOp::Jump:
        return "Jump";
    case BytecodeOp::JumpIfFalse:
        return "JumpIfFalse";
    case BytecodeOp::JumpIfTrue:
        return "JumpIfTrue";
    case BytecodeOp::JumpIfNumCompareFalse:
        return "JumpIfNumCompareFalse";
    case BytecodeOp::JumpIfNumCompareTrue:
        return "JumpIfNumCompareTrue";
    case BytecodeOp::RepeatCheck:
        return "RepeatCheck";
    case BytecodeOp::ForEachCheck:
        return "ForEachCheck";
    case BytecodeOp::SetForEachBound:
        return "SetForEachBound";
    case BytecodeOp::Wait:
        return "Wait";
    case BytecodeOp::BroadcastAndWait:
        return "BroadcastAndWait";
    case BytecodeOp::PlaySoundUntilDone:
        return "PlaySoundUntilDone";
    case BytecodeOp::RandomInt:
        return "RandomInt";
    case BytecodeOp::LetterOf:
        return "LetterOf";
    case BytecodeOp::LengthOf:
        return "LengthOf";
    case BytecodeOp::ValueEquals:
        return "ValueEquals";
    case BytecodeOp::ValueLess:
        return "ValueLess";
    case BytecodeOp::ValueGreater:
        return "ValueGreater";
    case BytecodeOp::Random:
        return "Random";
    case BytecodeOp::LetterOfVar:
        return "LetterOfVar";
    case BytecodeOp::LengthOfVar:
        return "LengthOfVar";
    case BytecodeOp::MathOp:
        return "MathOp";
    case BytecodeOp::NumEquals:
        return "NumEquals";
    case BytecodeOp::NumLess:
        return "NumLess";
    case BytecodeOp::NumGreater:
        return "NumGreater";
    case BytecodeOp::StrEquals:
        return "StrEquals";
    case BytecodeOp::StrLess:
        return "StrLess";
    case BytecodeOp::StrGreater:
        return "StrGreater";
    case BytecodeOp::SetEffectTo:
        return "SetEffectTo";
    case BytecodeOp::ChangeEffectBy:
        return "ChangeEffectBy";
    case BytecodeOp::GoToFrontBack:
        return "GoToFrontBack";
    case BytecodeOp::GoForwardBackwardLayers:
        return "GoForwardBackwardLayers";
    case BytecodeOp::CostumeNumberName:
        return "CostumeNumberName";
    case BytecodeOp::BackdropNumberName:
        return "BackdropNumberName";
    case BytecodeOp::SetRotationStyle:
        return "SetRotationStyle";
    case BytecodeOp::SetDragMode:
        return "SetDragMode";
    case BytecodeOp::CurrentDateTime:
        return "CurrentDateTime";
    case BytecodeOp::PopNumber:
        return "PopNumber";
    case BytecodeOp::PopString:
        return "PopString";
    case BytecodeOp::PopBoolean:
        return "PopBoolean";
    case BytecodeOp::PopColor:
        return "PopColor";
    case BytecodeOp::PopValue:
        return "PopValue";
    case BytecodeOp::Yield:
        return "Yield";
    case BytecodeOp::Halt:
        return "Halt";
    }
    return "<unknown op>";
}

bool isCallNative(BytecodeOp op) {
    switch (op) {
    case BytecodeOp::CallNative:
    case BytecodeOp::CallNativeNumber:
    case BytecodeOp::CallNativeString:
    case BytecodeOp::CallNativeBoolean:
    case BytecodeOp::CallNativeColor:
    case BytecodeOp::CallNativeValue:
    case BytecodeOp::CallNativeBlocking:
    case BytecodeOp::CallNativeBlockingValue:
        return true;
    default:
        return false;
    }
}

void appendOperandDetail(std::ostringstream &out, const BytecodeChunk &chunk, const BytecodeLinkTable *link, const BytecodeInstruction &instr) {
    switch (instr.op) {
    case BytecodeOp::PushConstNumber:
        if (instr.a < chunk.numberConstants.size()) out << "  ; " << chunk.numberConstants[instr.a];
        return;
    case BytecodeOp::PushConstString:
        if (instr.a < chunk.stringConstants.size()) out << "  ; \"" << chunk.stringConstants[instr.a] << "\"";
        return;
    case BytecodeOp::PushConstBoolean:
        if (instr.a < chunk.boolConstants.size()) out << "  ; " << (chunk.boolConstants[instr.a] ? "true" : "false");
        return;
    case BytecodeOp::PushConstColor:
        if (instr.a < chunk.colorConstants.size()) {
            const Color &c = chunk.colorConstants[instr.a];
            out << "  ; hue=" << c.hue << " sat=" << c.saturation << " bri=" << c.brightness << " trans=" << c.transparency;
        }
        return;
    case BytecodeOp::PushConstValue:
        if (instr.a < chunk.constants.size()) out << "  ; " << chunk.constants[instr.a].asString();
        return;

    case BytecodeOp::PushVarNumber:
    case BytecodeOp::PushVarString:
    case BytecodeOp::PushVarBoolean:
    case BytecodeOp::PushVarColor:
    case BytecodeOp::PushVarValue:
    case BytecodeOp::StoreVarNumber:
    case BytecodeOp::StoreVarString:
    case BytecodeOp::StoreVarBoolean:
    case BytecodeOp::StoreVarColor:
    case BytecodeOp::StoreVarValue:
    case BytecodeOp::AppendVarString:
    case BytecodeOp::ChangeVarNumber:
        out << "  ; var \"" << variableNameForSlot(chunk, instr.a) << "\"";
        return;

    case BytecodeOp::PushList:
    case BytecodeOp::AddToList:
    case BytecodeOp::DeleteFromList:
    case BytecodeOp::DeleteAllOfList:
    case BytecodeOp::InsertInList:
    case BytecodeOp::InsertThenDelete:
    case BytecodeOp::ReplaceInList:
    case BytecodeOp::ItemOfList:
    case BytecodeOp::ItemNumOfList:
    case BytecodeOp::LengthOfList:
    case BytecodeOp::ListContainsItem:
    case BytecodeOp::ShowListMonitor:
    case BytecodeOp::HideListMonitor:
        out << "  ; list \"" << listNameForSlot(chunk, instr.a) << "\"";
        return;

    case BytecodeOp::ShowVariableMonitor:
    case BytecodeOp::HideVariableMonitor:
        out << "  ; var \"" << variableNameForSlot(chunk, instr.a) << "\"";
        return;

    case BytecodeOp::PushArg:
        out << "  ; arg slot " << instr.a;
        return;

    case BytecodeOp::CallProcedure:
    case BytecodeOp::CallProcedureValue:
        if (instr.a < chunk.procedures.size()) {
            out << "  ; \"" << stringAt(chunk, chunk.procedures[instr.a].procCodeIndex) << "\", argCount=" << instr.b;
        }
        return;

    case BytecodeOp::CallLegacyReporter:
    case BytecodeOp::CallLegacyStatement:
    case BytecodeOp::EscapeToLegacyThread:
        out << "  ; " << escapeTargetForSlot(link, instr.a);
        return;

    case BytecodeOp::Jump:
    case BytecodeOp::JumpIfFalse:
    case BytecodeOp::JumpIfTrue:
    case BytecodeOp::RepeatCheck:
        out << "  ; -> #" << instr.a;
        return;

    case BytecodeOp::JumpIfNumCompareFalse:
    case BytecodeOp::JumpIfNumCompareTrue: {
        static const char *kinds[] = {"==", "<", ">"};
        const auto kind = static_cast<uint8_t>(instr.b);
        out << "  ; -> #" << instr.a << ", " << (kind < 3 ? kinds[kind] : "?");
        return;
    }

    case BytecodeOp::ForEachCheck:
        out << "  ; -> #" << instr.a << ", var \"" << variableNameForSlot(chunk, instr.b) << "\"";
        return;

    case BytecodeOp::MathOp:
        out << "  ; " << mathOpName(static_cast<BytecodeMathOp>(instr.b));
        return;

    case BytecodeOp::SetEffectTo:
    case BytecodeOp::ChangeEffectBy:
        out << "  ; " << effectName(static_cast<BytecodeEffect>(instr.b));
        return;

    case BytecodeOp::GoToFrontBack:
        out << "  ; " << (instr.b == 0 ? "front" : "back");
        return;

    case BytecodeOp::GoForwardBackwardLayers:
        out << "  ; " << (instr.b == 0 ? "forward" : "backward");
        return;

    case BytecodeOp::CostumeNumberName:
    case BytecodeOp::BackdropNumberName:
        out << "  ; " << (instr.b == 0 ? "name" : "number");
        return;

    case BytecodeOp::SetRotationStyle:
        out << "  ; " << (instr.b == 0 ? "left-right" : (instr.b == 1 ? "don't rotate" : "all around"));
        return;

    case BytecodeOp::SetDragMode:
        out << "  ; " << (instr.b == 0 ? "not draggable" : "draggable");
        return;

    case BytecodeOp::CurrentDateTime: {
        static const char *fields[] = {"YEAR", "MONTH", "DATE", "DAYOFWEEK", "HOUR", "MINUTE", "SECOND"};
        out << "  ; " << (instr.b < 7 ? fields[instr.b] : "<?>");
        return;
    }

    default:
        if (isCallNative(instr.op)) {
            out << "  ; " << opcodeNameForSlot(chunk, instr.a) << ", argCount=" << instr.b;
            if (link != nullptr && instr.a < link->positional.size()) {
                const BytecodePositionalFn &fn = link->positional[instr.a];
                if (fn.nn_n || fn.n_n || fn.b_b || fn.bb_b || fn.ss_s || fn.ss_b || fn.s_n || fn.ns_s ||
                    fn.voidFn || fn.n_void || fn.nn_void || fn.s_void || fn.sn_void || fn.c_void ||
                    fn.spriteS_n || fn.spriteS_b || fn.sprite_n || fn.sprite_b || fn.sprite_s || fn.v_void || fn.v_b || fn.spriteV_b || fn.spriteSS_v) out << " [positional fast path]";
            }
        }
        return;
    }
}

void writeInstructions(std::ostringstream &out, const BytecodeChunk &chunk, const BytecodeLinkTable *link) {
    out << "Instructions (" << chunk.instructions.size() << "):\n";
    for (size_t i = 0; i < chunk.instructions.size(); i++) {
        const BytecodeInstruction &instr = chunk.instructions[i];
        out << "  #" << i << "  " << mnemonic(instr.op);

        if (instr.a != invalidBytecodeIndex) out << " a=" << instr.a;
        if (instr.b != invalidBytecodeIndex) out << " b=" << instr.b;

        appendOperandDetail(out, chunk, link, instr);
        out << "\n";
    }
}

} // namespace

std::string disassemble(const BytecodeChunk &chunk, const BytecodeLinkTable *link) {
    std::ostringstream out;

    size_t escapeCount = 0;
    for (const auto &instr : chunk.instructions) {
        if (instr.op == BytecodeOp::CallLegacyReporter || instr.op == BytecodeOp::CallLegacyStatement || instr.op == BytecodeOp::EscapeToLegacyThread) escapeCount++;
    }

    out << "BytecodeChunk: " << chunk.instructions.size() << " instructions, "
        << chunk.scripts.size() << " scripts, " << chunk.procedures.size() << " procedures, "
        << escapeCount << " escape-hatch instruction(s)"
        << (link == nullptr ? " (unlinked -- escape targets shown as raw slots)" : "") << "\n\n";

    out << "Scripts (" << chunk.scripts.size() << "):\n";
    for (size_t i = 0; i < chunk.scripts.size(); i++) {
        const BytecodeScript &script = chunk.scripts[i];
        out << "  [" << i << "] " << stringAt(chunk, script.opcodeIndex)
            << " -> entry #" << indexOrDash(script.entryInstruction) << "\n";
    }
    out << "\n";

    out << "Procedures (" << chunk.procedures.size() << "):\n";
    for (size_t i = 0; i < chunk.procedures.size(); i++) {
        const BytecodeProcedure &proc = chunk.procedures[i];
        out << "  [" << i << "] \"" << stringAt(chunk, proc.procCodeIndex) << "\""
            << " argCount=" << proc.argCount
            << " warp=" << (proc.runWithoutScreenRefresh ? "true" : "false")
            << " -> entry #" << indexOrDash(proc.entryInstruction);
        if (proc.argumentNamesCount > 0) {
            out << " args=(";
            for (BytecodeIndex a = 0; a < proc.argumentNamesCount; a++) {
                if (a > 0) out << ", ";
                out << stringAt(chunk, proc.argumentNamesStart + a);
            }
            out << ")";
        }
        out << "\n";
    }
    out << "\n";

    writeInstructions(out, chunk, link);

    return out.str();
}

const char *opMnemonic(BytecodeOp op) {
    return mnemonic(op);
}

} // namespace BytecodeDisassembler
