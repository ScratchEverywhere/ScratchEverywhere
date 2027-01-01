#pragma once
#include "bytecode.hpp"
#include "types.hpp"
#include <functional>
#include <os.hpp>
#include <se_export.hpp>
#include <unordered_map>
#include <unordered_set>

namespace MonitorDisplayNames {
constexpr std::array<std::pair<std::string_view, std::string_view>, 4> SIMPLE_MONITORS{
    std::make_pair("sensing_timer", "timer"),
    std::make_pair("sensing_username", "username"),
    std::make_pair("sensing_loudness", "loudness"),
    std::make_pair("sensing_answer", "answer"),
};

constexpr std::array<std::pair<std::string_view, std::string_view>, 6> SPRITE_MONITORS{
    std::make_pair("motion_xposition", "x position"),
    std::make_pair("motion_yposition", "y position"),
    std::make_pair("motion_direction", "direction"),
    std::make_pair("sound_volume", "volume"),
    std::make_pair("looks_size", "size"),
};

constexpr std::array<std::pair<std::string_view, std::string_view>, 7> CURRENT_MENU_MONITORS{
    std::make_pair("YEAR", "year"),
    std::make_pair("MONTH", "month"),
    std::make_pair("DATE", "date"),
    std::make_pair("DAYOFWEEK", "day of week"),
    std::make_pair("HOUR", "hour"),
    std::make_pair("MINUTE", "minute"),
    std::make_pair("SECOND", "second"),
};

inline std::string_view getSimpleMonitorName(std::string_view opcode) {
    for (const auto &[op, displayName] : SIMPLE_MONITORS) {
        if (op == opcode) return displayName;
    }
    return opcode;
}

inline std::string_view getSpriteMonitorName(std::string_view opcode) {
    for (const auto &[op, displayName] : SPRITE_MONITORS) {
        if (op == opcode) return displayName;
    }
    return opcode;
}

inline std::string_view getCurrentMenuMonitorName(std::string_view menuValue) {
    for (const auto &[menu, displayName] : CURRENT_MENU_MONITORS) {
        if (menu == menuValue) return displayName;
    }
    return menuValue;
}
} // namespace MonitorDisplayNames

class SE_EXPORT BlockExecutor {
  public:
    static std::unordered_map<std::string, BlockFunc> &getHandlers(); // every type of block is stored here (no differentiation between blocks, values, etc.)
    static std::unordered_map<std::string, std::vector<BytecodeInputSignature>> &getInputSignatures();
    static std::unordered_map<std::string, BytecodePositionalFn> &getPositionalHandlers();
    static std::unordered_set<std::string> &getBlockingBlocks();

    static void linkPointers(Sprite *sprite);

    static void executeKeyHats();
    static void executeEdgeHats();

    static void resetEdgeHats();
    static void doSpriteClicking();

    /**
     * Starts a new thread
     * @param sprite pointer of the Sprite
     * @param blockID pointer of the hat block
     * @param shouldRestart if the specified hat block already has threads running, setting this to `true` will end those threads and start a new one. `false` will not start a new thread and let the running ones finish.
     */
    static ScriptThread *startThread(Sprite *sprite, Block *blockID, bool shouldRestart = true);
    static void runThreads();
    // Reconcile clone deletion and layer ordering after both execution engines have run.
    static void cleanupSprites();
    static void removeDeletedSprites();
    static BlockResult runThread(ScriptThread &thread, Sprite &sprite);
    static std::vector<ScriptThread *> threads;

    static uint64_t nextThreadId();
    static uint64_t lastThreadId;

    static void stopRunningThreads() { stoppedUpTo = lastThreadId; }
    static bool startedAfterStop(uint64_t id) { return stoppedUpTo != 0 && id > stoppedUpTo; }
    static void finishStoppedThreads();
    static uint64_t stoppedUpTo;

    enum class ThreadWait { Over,
                            Pass,
                            Frame };
    static ThreadWait waitForThreads(const std::vector<uint64_t> &ids);
    static bool yieldedFrame;
    static bool firstPass;
    static void startFrame();
    static void removeFinished(bool all);
    static void stopOtherScripts(Sprite *sprite, ScriptThread *except);

    /**
     * Starts the script under a hat block.
     * @param shouldRestart if the hat already has a running thread: true stops it and starts a new one, false leaves it alone.
     * @return the new thread's id, or 0 if nothing was started.
     */
    static uint64_t startHat(Sprite *sprite, Block *hat, bool shouldRestart = true);

    /**
     * Starts every "when I receive" hat listening for the given broadcast (case-insensitive).
     * @return the ids of the threads that were started.
     */
    static std::vector<uint64_t> startBroadcastHats(const std::string &broadcast);
    static void resetBroadcastReceivers();

    // If true, all sprites will be sorted at the end of the frame.
    static bool sortSprites;
    static bool spritesPendingDelete;
    static std::vector<Sprite *> deletedSprites;

    /**
     * Goes through every `block` in every `sprite` to find and run a block with the specified `opCode`.
     * @param opCodeToFind Name of the block to run
     */
    static void runAllBlocksByOpcode(const std::string &opcodeToFind, std::vector<ScriptThread *> *out = nullptr);
    static void runAllBlocksByOpcodeInSprite(const std::string &opcode, Sprite *sprite, std::vector<ScriptThread *> *out = nullptr);

    static Variable *getVariable(const std::string &variableId, Sprite *sprite);
    static Variable &createVariable(const std::string &variableId, Sprite *sprite);

    /**
     * Gets the Value of the specified Scratch variable.
     * @param variableId ID of the variable to find
     * @param sprite Pointer to the sprite the variable is inside. If the variable is global, it would be in the Stage Sprite.
     * @return The Value of the Variable.
     */
    static Value getVariableValue(const std::string &variableId, Sprite *sprite);

    /**
     * Gets the Value of the specified Scratch variable.
     * @param variableId ID of the variable to find
     * @param sprite Pointer to the sprite the variable is inside. If the variable is global, it would be in the Stage Sprite.
     * @return The Value of the Variable.
     */
    template <typename T>
    static T getVariableValueAs(const std::string &variableId, Sprite *sprite);

    /**
     * Gets the Value of the specified Scratch variable.
     * @param var Pointer to the Variable
     * @return The Value of the Variable.
     */
    template <typename T>
    static T getVariableValueAs(Variable *var);

    /**
     * Gets the Value of the specified Scratch list.
     * @param listId ID of the list to find
     * @param sprite Pointer to the sprite the list is inside. If the list is global, it would be in the Stage Sprite.
     * @return The Value of the List.
     */
    static Value getListValue(const std::string &listId, Sprite *sprite);

    /**
     * Updates the values of all visible Monitors.
     */
    static void updateMonitors(ScriptThread *thread);

    /**
     * Sets the Value of the specified Scratch variable.
     * @param variableId ID of the variable to find
     * @param newValue the new Value to set.
     * @param sprite Pointer to the sprite the variable is inside. If the variable is global, it would be in the Stage Sprite.
     */
    static void setVariableValue(const std::string &variableId, const Value &newValue, Sprite *sprite);

#ifdef ENABLE_CLOUDVARS
    /**
     * Called when a cloud variable is changed by another user. Updates that variable
     * @param name The name of the updated variable
     * @param value The new value of the variable
     */
    static void handleCloudVariableChange(const std::string &name, const std::string &value);
#endif

    // For the `Timer` Scratch block.
    static Timer clock;
    static double frameClockMs;
    static double timerStartMs;
    static void tickFrameClock();
    static void resetTimer();
    static double timerSeconds();

    static int dragPositionOffsetX;
    static int dragPositionOffsetY;
};

#define GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(T)                        \
    extern template T BlockExecutor::getVariableValueAs<T>(Variable *); \
    extern template T BlockExecutor::getVariableValueAs<T>(const std::string &, Sprite *)

GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(Value);
GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(double);
GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(std::string);
GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(bool);
GET_VARIABLE_VALUE_AS_TEMPLATE_EXTERN(Color);
