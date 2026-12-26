#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_thread.h>
#include <chrono>
#include <mutex>
#include <thread.hpp>
#include <thread>
struct SE_Thread::Impl {
    SDL_Thread *thread;
};
struct Context {
    void (*fn)(void *);
    void *args;
    int priority;
};
static int entry(void *p) {
    auto *ctx = static_cast<Context *>(p);
    auto fn = ctx->fn;
    auto args = ctx->args;
    int priority = ctx->priority;
    delete ctx;
    if (priority >= 999) SDL_SetCurrentThreadPriority(SDL_THREAD_PRIORITY_HIGH);
    fn(args);
    return 0;
}
SE_Thread::SE_Thread() = default;
SE_Thread::~SE_Thread() { join(); }
bool SE_Thread::create(void (*fn)(void *), void *args, size_t stack, int priority, int, const std::string &name) {
    if (impl) return false;
    auto *ctx = new Context{fn, args, priority};
    auto properties = SDL_CreateProperties();
    SDL_SetPointerProperty(properties, SDL_PROP_THREAD_CREATE_ENTRY_FUNCTION_POINTER, reinterpret_cast<void *>(entry));
    SDL_SetPointerProperty(properties, SDL_PROP_THREAD_CREATE_USERDATA_POINTER, ctx);
    SDL_SetStringProperty(properties, SDL_PROP_THREAD_CREATE_NAME_STRING, name.c_str());
    SDL_SetNumberProperty(properties, SDL_PROP_THREAD_CREATE_STACKSIZE_NUMBER, stack ? stack : 512 * 1024);
    auto *thread = SDL_CreateThreadWithProperties(properties);
    SDL_DestroyProperties(properties);
    if (!thread) {
        delete ctx;
        return false;
    }
    impl = new Impl{thread};
    return true;
}
void SE_Thread::join() {
    if (impl) {
        SDL_WaitThread(impl->thread, nullptr);
        delete impl;
        impl = nullptr;
    }
}
void SE_Thread::detach() {
    if (impl) {
        SDL_DetachThread(impl->thread);
        delete impl;
        impl = nullptr;
    }
}
void SE_Thread::sleep(uint16_t ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
unsigned SE_Thread::getCurrentThreadId() { return static_cast<unsigned>(SDL_GetCurrentThreadID()); }
struct SE_Mutex::Impl {
    std::mutex mutex;
};
SE_Mutex::SE_Mutex() { init(); }
SE_Mutex::~SE_Mutex() { delete impl; }
void SE_Mutex::init() {
    if (!impl) impl = new Impl;
}
void SE_Mutex::lock() { impl->mutex.lock(); }
void SE_Mutex::unlock() { impl->mutex.unlock(); }
bool SE_Mutex::tryLock() { return impl->mutex.try_lock(); }
