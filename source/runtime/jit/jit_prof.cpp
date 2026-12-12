// linux x86-64 only rn
#if defined(SE_JIT) && defined(__linux__) && defined(__x86_64__)
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <pthread.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <thread>
#include <ucontext.h>
#include <unistd.h>

extern "C" __attribute__((used, noinline)) void se_prof_anchor() {}

namespace {

struct Sample {
    uint64_t ip;
    uint64_t ra[4];
    uint32_t tid;
    uint32_t pad;
};

constexpr size_t capacity = 1 << 20;
Sample *samples = nullptr;
std::atomic<size_t> head{0};
uintptr_t stackLow = 0, stackHigh = 0;
pid_t mainTid = 0;
int outFd = -1;

void handler(int, siginfo_t *, void *ctxRaw) {
    const size_t at = head.fetch_add(1, std::memory_order_relaxed);
    if (at >= capacity) return;
    Sample &s = samples[at];
    const ucontext_t *ctx = static_cast<const ucontext_t *>(ctxRaw);
    s.ip = static_cast<uint64_t>(ctx->uc_mcontext.gregs[REG_RIP]);
    s.tid = static_cast<uint32_t>(syscall(SYS_gettid));
    for (uint64_t &r : s.ra)
        r = 0;
    if (s.tid != static_cast<uint32_t>(mainTid)) return;
    const uintptr_t sp = static_cast<uintptr_t>(ctx->uc_mcontext.gregs[REG_RSP]);
    uintptr_t fp = static_cast<uintptr_t>(ctx->uc_mcontext.gregs[REG_RBP]);
    for (int i = 0; i < 4; i++) {
        if (fp < sp || fp + 16 > stackHigh || (fp & 7) != 0) break;
        s.ra[i] = *reinterpret_cast<const uint64_t *>(fp + 8);
        const uintptr_t next = *reinterpret_cast<const uintptr_t *>(fp);
        if (next <= fp) break;
        fp = next;
    }
}

void flusher() {
    size_t written = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        const size_t now = std::min(head.load(std::memory_order_relaxed), capacity);
        while (written < now) {
            const size_t n = now - written;
            const ssize_t w = ::write(outFd, samples + written, n * sizeof(Sample));
            if (w <= 0) break;
            written += static_cast<size_t>(w) / sizeof(Sample);
        }
    }
}

__attribute__((constructor)) void init() {
    const char *path = std::getenv("SE_PROF_SAMPLES");
    if (path == nullptr) return;
    outFd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (outFd < 0) return;
    pthread_attr_t attr;
    void *low = nullptr;
    size_t size = 0;
    if (pthread_getattr_np(pthread_self(), &attr) == 0) {
        pthread_attr_getstack(&attr, &low, &size);
        pthread_attr_destroy(&attr);
    }
    stackLow = reinterpret_cast<uintptr_t>(low);
    stackHigh = stackLow + size;
    mainTid = static_cast<pid_t>(syscall(SYS_gettid));
    samples = static_cast<Sample *>(std::calloc(capacity, sizeof(Sample)));
    const uint64_t bias = reinterpret_cast<uint64_t>(&se_prof_anchor);
    (void)!::write(outFd, &bias, sizeof bias);
    struct sigaction sa = {};
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGPROF, &sa, nullptr);
    itimerval timer = {{0, 500}, {0, 500}};
    setitimer(ITIMER_PROF, &timer, nullptr);
    std::thread(flusher).detach();
}

} // namespace
#endif
