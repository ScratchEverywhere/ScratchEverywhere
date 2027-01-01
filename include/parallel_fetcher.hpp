#pragma once
#include <cstddef>
#include <functional>
#include <memory>
#include <se_export.hpp>
#include <string>
#include <thread.hpp>
#include <vector>

namespace Http {
class Session;
}

struct SE_EXPORT FetchResult {
    size_t index = 0;
    bool ok = false;
    std::string data;
    std::string error;
};

class SE_EXPORT ParallelFetcher {
  public:
    ParallelFetcher(std::vector<std::string> urls, size_t threads, std::function<bool()> cancelled);
    ~ParallelFetcher();
    ParallelFetcher(const ParallelFetcher &) = delete;
    ParallelFetcher &operator=(const ParallelFetcher &) = delete;

    bool next(FetchResult &out);

    static size_t defaultThreads();

  private:
    static void workerMain(void *self);
    void run();
    bool isStopped();
    void fetchInline(FetchResult &out);

    std::vector<std::string> urls;
    std::function<bool()> cancelled;
    std::vector<std::unique_ptr<SE_Thread>> workers;
    std::unique_ptr<Http::Session> inlineSession;
    SE_Mutex mutex;
    std::vector<FetchResult> results;
    size_t nextIndex = 0;
    size_t returned = 0;
    size_t bufferedBytes = 0;
    size_t maxBuffered = 0;
    bool stop = false;
};
