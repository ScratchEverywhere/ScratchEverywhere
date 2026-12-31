#pragma once
#include "bytecode.hpp"
#ifdef SE_BYTECODE_STATS
#include "bytecode_analysis.hpp"
#include <unordered_map>
#endif
#include "types.hpp"
#include <se_export.hpp>
#include <string>
#include <vector>

class SE_EXPORT BytecodeExecutor {
  public:
    static std::vector<BytecodeThread *> threads;

    static BytecodeThread *startThread(Sprite *sprite, Block *hat, bool shouldRestart = true);

    static void buildCloneLinkTable(Sprite *clone, Sprite *original);

    static bool isRunning(Sprite *sprite, Block *hat);

    static void stopThread(Sprite *sprite, Block *hat);
    static void removeFinished(bool all);

    static void stopAllThreads();

    static void rebuildThreadIndex();

    static void runThreads();

    static void runThread(BytecodeThread &thread);

    static void dumpThreads();

    static int64_t fastPassesLeft;
    static uint64_t fastPassesTaken;
    static Timer *fastPassTimer;
    static double fastPassWorkMs;
    static bool fastPass(const BytecodeThread &thread);

    static bool sliceIdle;
    static bool passIdle;

#ifdef SE_BYTECODE_STATS
    static std::unordered_map<const BytecodeChunk *, std::vector<BytecodeValueType>> factTables;
    static std::string takeStatsReport();
#endif
};
