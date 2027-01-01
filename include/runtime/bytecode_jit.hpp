#pragma once
#include "value_list.hpp"
#include "bytecode.hpp"
#include <cstdint>
#include <memory>
#include <se_export.hpp>
#include <vector>

class Value;

SE_EXPORT double bytecodeMathOpApply(BytecodeMathOp op, double value);
SE_EXPORT size_t bytecodeResolveListIndex(const Value &index, size_t size);

#ifdef SE_JIT

struct List;
SE_EXPORT void bytecodeListInsert(List &list, const Value &index, Value item);
SE_EXPORT void bytecodeListDelete(List &list, const Value &index);
SE_EXPORT void bytecodeListInsertThenDelete(List &list, const Value &insertAt, Value item, const Value &deleteAt);
SE_EXPORT void bytecodeListReplace(List &list, const Value &index, const Value &item);
SE_EXPORT size_t bytecodeFindInList(const ValueList &items, const Value &target);

namespace BytecodeJit {

enum class Result : uint32_t {
    Interpret = 0,
    Yield = 1,
};

SE_EXPORT bool enabled();
#ifdef SE_SLJIT_SOFT_F64
SE_EXPORT void setAccurateFloats(bool accurate);
#endif

SE_EXPORT size_t codeBytes();

SE_EXPORT size_t analysisBytes();

SE_EXPORT void compile(const BytecodeChunk &chunk, const BytecodeLinkTable &link);

SE_EXPORT bool tierUp(const BytecodeChunk &chunk, const BytecodeLinkTable &link, BytecodeIndex head);

SE_EXPORT void requestTierUp(const BytecodeChunk &chunk, const BytecodeLinkTable &link, BytecodeIndex head);
SE_EXPORT long tierUpPolls();

SE_EXPORT void installFinished();
SE_EXPORT void shutdownBackground();

SE_EXPORT Result run(const BytecodeChunk &chunk, BytecodeThread &thread, uint32_t entryId, Timer &sliceTimer, bool &sliceTimerStarted);

} // namespace BytecodeJit

#endif
