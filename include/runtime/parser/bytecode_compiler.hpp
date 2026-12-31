#pragma once
#include "bytecode.hpp"
#include <se_export.hpp>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct ParsedInput;

class SE_EXPORT BytecodeCompiler {
  public:
    using CustomCompileFn = bool (*)(BytecodeCompiler &compiler, Block *block, BytecodeIndex &outFirstInstr);
    static std::unordered_map<std::string, CustomCompileFn> &getCustomCompilers();

    static void setReservedLiterals(std::unordered_set<std::string> names);
    static void clearReservedLiterals();
    static const std::unordered_set<std::string> &getReservedLiterals();
    static Value savedListItem(const sejson::Value &item, const std::unordered_set<std::string> &reserved);

    explicit BytecodeCompiler(Sprite *sprite) : sprite_(sprite) {}

    void convertIfNeeded(BytecodeStackKind from, BytecodeStackKind to);
    bool isStaticallyKind(const ParsedInput *input, BytecodeStackKind kind);

    Sprite *sprite() const { return sprite_; }
    const std::vector<std::string> *currentArgumentNames() const { return currentArgumentNames_; }

    BytecodeIndex here() const { return static_cast<BytecodeIndex>(chunk_.instructions.size()); }
    void emitPushVar(BytecodeIndex slot, BytecodeStackKind wanted);
    BytecodeIndex emit(BytecodeOp op, BytecodeIndex a = invalidBytecodeIndex, BytecodeIndex b = invalidBytecodeIndex);
    void patchJumpTarget(BytecodeIndex jumpInstr, BytecodeIndex target);

    void compileOperand(const ParsedInput *input, BytecodeStackKind wanted);
    void compileInput(Block *block, const std::string &inputName, BytecodeStackKind wanted);
    void compileInputKeepNaN(Block *block, const std::string &inputName, BytecodeStackKind wanted);
    bool takeKeepNaN() {
        const bool keep = keepNaN_;
        keepNaN_ = false;
        return keep;
    }

    BytecodeIndex compileConditionalJump(Block *block, const std::string &inputName, bool jumpIfTrue);

    static Block *substackBlock(Block *block, const std::string &inputName);

    bool compileBlockChain(Block *start, Block *stopBlock, BytecodeIndex &outFirstInstr);
    bool compileSubstack(Block *block, const std::string &inputName, Block *stopBlock, BytecodeIndex &outFirstInstr);

    BytecodeIndex variableSlot(const std::string &variableId);
    BytecodeIndex listSlot(const std::string &listId);
    BytecodeIndex escapeSlot(Block *block);
    BytecodeIndex opcodeSlot(const std::string &opcode, const std::vector<BytecodeInputSignature> &signature);

    BytecodeIndex registerProcedure(Block *definitionBlock, const std::string &proccode);
    BytecodeIndex procedureSlot(Block *definitionBlock) const;

    static bool drawsRandom(const ParsedInput *input);
    static bool mayProduceNaN(Block *block);
    void findRedrawingCalls(const std::vector<Block *> &roots);
    bool redrawsInputs(Block *call) const { return redrawingCalls_.count(call) != 0; }
    void setCurrentProcedure(Block *definitionBlock) { stopReturns_ = stopReturningProcedures_.count(definitionBlock) != 0; }
    bool stopReturns() const { return stopReturns_; }

    bool inStatementContext() const { return statementContext_; }
    uint32_t blockDepth() const { return blockDepth_; }
    void recordCallSite(BytecodeIndex pc) {
        chunk_.callSitePcs.push_back(pc);
        chunk_.callSiteDepths.push_back(blockDepth_);
    }

    BytecodeChunk &chunk() { return chunk_; }
    BytecodeLinkTable &link() { return link_; }
    void setCurrentArgumentNames(const std::vector<std::string> *names) { currentArgumentNames_ = names; }

  private:
    bool mergeDelete(Block *insert, Block *stopBlock);

    Sprite *sprite_ = nullptr;
    BytecodeChunk chunk_;
    BytecodeLinkTable link_;

    std::unordered_map<std::string, BytecodeIndex> opcodeSlotMap_;
    std::unordered_map<std::string, BytecodeIndex> variableSlotMap_;
    std::unordered_map<std::string, BytecodeIndex> listSlotMap_;
    std::unordered_map<Block *, BytecodeIndex> escapeBlockMap_;
    std::unordered_map<Block *, BytecodeIndex> procedureSlotMap_;

    const std::vector<std::string> *currentArgumentNames_ = nullptr;
    std::unordered_set<Block *> redrawingCalls_;
    std::unordered_set<Block *> stopReturningProcedures_;
    bool stopReturns_ = false;
    bool statementContext_ = false;
    bool keepNaN_ = false;
    uint32_t blockDepth_ = 0;
};
