#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <playdate.hpp>
#include <stackswitch.h>

int main(int argc, char **argv);
void mainLoop();
void playdateShutdown();

extern "C" {
PlaydateAPI *se_pd = nullptr;
}

namespace Playdate {
bool appRunning = false;
bool displayDirty = false;
} // namespace Playdate

#ifndef SE_PLAYDATE_STACK_KB
#define SE_PLAYDATE_STACK_KB 256
#endif

namespace {
constexpr size_t StackSize = SE_PLAYDATE_STACK_KB * 1024;
constexpr size_t GuardSize = 256;
constexpr unsigned char Fill = 0xA5;

unsigned char *stackBase = nullptr;
bool booted = false;
const char *stopReason = "Scratch Everywhere has stopped.";

uintptr_t runMain(void *) {
    return static_cast<uintptr_t>(main(0, nullptr));
}

uintptr_t runShutdown(void *) {
    playdateShutdown();
    return 0;
}

uintptr_t runFrame(void *) {
    mainLoop();
    return 0;
}

uintptr_t callOnStack(uintptr_t (*fn)(void *)) {
    return se_call_on_stack(fn, nullptr, stackBase + StackSize);
}

bool guardIntact() {
    for (size_t i = 0; i < GuardSize; i++)
        if (stackBase[i] != Fill) return false;
    return true;
}

void checkStack() {
    if (guardIntact()) return;
    se_pd->system->logToConsole("Stack overflow: %u KB was not enough (SE_PLAYDATE_STACK_KB)", static_cast<unsigned>(StackSize / 1024));
    stopReason = "Out of stack.";
    Playdate::appRunning = false;
}

void boot() {
    stackBase = static_cast<unsigned char *>(std::malloc(StackSize));
    if (!stackBase) {
        se_pd->system->logToConsole("Could not allocate the stack");
        stopReason = "Out of memory.";
        return;
    }
    std::memset(stackBase, Fill, GuardSize);

    callOnStack(runMain);
    checkStack();
}

int update(void *) {
    if (!booted) {
        booted = true;
        boot();
    }

    if (Playdate::appRunning) {
        callOnStack(runFrame);
        checkStack();
    } else {
        se_pd->graphics->clear(kColorWhite);
        se_pd->graphics->drawText(stopReason, std::strlen(stopReason), kASCIIEncoding, 8, 8);
        Playdate::displayDirty = true;
    }

    const bool dirty = Playdate::displayDirty;
    Playdate::displayDirty = false;
    return dirty ? 1 : 0;
}
} // namespace

int luaUpdate(lua_State *) {
    update(nullptr);
    return 0;
}

extern "C" int eventHandler(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
    (void)arg;
    switch (event) {
    case kEventInit:
        se_pd = playdate;
        playdate->display->setRefreshRate(50);
        break;
    case kEventInitLua:
        Playdate::registerLua();
        {
            const char *err = nullptr;
            if (!playdate->lua->addFunction(luaUpdate, "se_update", &err)) {
                playdate->system->logToConsole("Could not register se_update: %s", err ? err : "?");
            }
        }
        break;
    case kEventTerminate:
        if (booted && stackBase && Playdate::appRunning) callOnStack(runShutdown);
        break;
    default:
        break;
    }
    return 0;
}
