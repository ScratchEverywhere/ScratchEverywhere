#ifdef ENABLE_DOWNLOAD
#include "parallel_fetcher.hpp"
#include <net/http.hpp>

namespace {
constexpr size_t maxBufferedBytes = 32 * 1024 * 1024;
constexpr size_t workerStackSize = 128 * 1024;
} // namespace

size_t ParallelFetcher::defaultThreads() {
#if defined(__3DS__) || defined(__NDS__) || defined(VITA) || defined(__PSP__) || defined(__WII__) || defined(__GAMECUBE__) || defined(__XBOX__) || defined(__PLAYDATE__)
    return 1;
#else
    return 4;
#endif
}

ParallelFetcher::ParallelFetcher(std::vector<std::string> urls, size_t threads, std::function<bool()> cancelled) : urls(std::move(urls)), cancelled(std::move(cancelled)), maxBuffered(threads * 2) {
    mutex.init();
    for (size_t i = 0; i < threads && threads > 1; i++) {
        auto worker = std::make_unique<SE_Thread>();
        if (worker->create(workerMain, this, workerStackSize, 1, -1, "fetchWorker")) workers.push_back(std::move(worker));
    }
}

ParallelFetcher::~ParallelFetcher() {
    mutex.lock();
    stop = true;
    mutex.unlock();
    for (auto &worker : workers)
        worker->join();
}

void ParallelFetcher::workerMain(void *self) { static_cast<ParallelFetcher *>(self)->run(); }

bool ParallelFetcher::isStopped() {
    mutex.lock();
    const bool stopped = stop;
    mutex.unlock();
    return stopped || (cancelled && cancelled());
}

void ParallelFetcher::run() {
    Http::Session session;
    HttpOptions options;
    options.cancelled = [this] { return isStopped(); };

    for (;;) {
        size_t index = 0;
        mutex.lock();
        const bool finished = stop || nextIndex >= urls.size();
        const bool full = results.size() >= maxBuffered || bufferedBytes >= maxBufferedBytes;
        if (!finished && !full) index = nextIndex++;
        mutex.unlock();

        if (finished) return;
        if (full) {
            SE_Thread::sleep(5);
            continue;
        }

        FetchResult result;
        result.index = index;
        HttpResponse response;
        result.ok = session.get(urls[index], result.data, response, options);
        result.error = response.error;

        mutex.lock();
        bufferedBytes += result.data.size();
        results.push_back(std::move(result));
        mutex.unlock();
    }
}

void ParallelFetcher::fetchInline(FetchResult &out) {
    if (!inlineSession) inlineSession = std::make_unique<Http::Session>();
    out = FetchResult();
    out.index = nextIndex++;
    HttpOptions options;
    options.cancelled = cancelled;
    HttpResponse response;
    out.ok = inlineSession->get(urls[out.index], out.data, response, options);
    out.error = response.error;
}

bool ParallelFetcher::next(FetchResult &out) {
    if (returned >= urls.size()) return false;

    if (workers.empty()) {
        fetchInline(out);
        returned++;
        return true;
    }

    for (;;) {
        mutex.lock();
        if (!results.empty()) {
            out = std::move(results.front());
            results.erase(results.begin());
            bufferedBytes -= out.data.size();
            mutex.unlock();
            returned++;
            return true;
        }
        mutex.unlock();
        if (cancelled && cancelled()) return false;
        SE_Thread::sleep(5);
    }
}
#endif
