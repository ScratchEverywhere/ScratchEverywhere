#pragma once
#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
#include "version_config.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <se_export.hpp>
#include <string>
#include <utility>
#include <vector>

struct SE_EXPORT HttpOptions {
    int timeoutMs = 30000;
    int maxRedirects = 5;
    std::string userAgent = std::string("ScratchEverywhere/") + SE_VERSION_STRING;
    std::vector<std::pair<std::string, std::string>> headers;

    std::string method = "GET";
    std::string body;

    bool acceptErrorStatus = false;

    std::function<bool()> cancelled;
};

struct SE_EXPORT HttpResponse {
    int status = 0;
    std::map<std::string, std::string> headers;
    std::string finalUrl;
    std::string error;
};

using HttpSink = std::function<bool(const uint8_t *data, size_t len)>;

// Called once when an asynchronous request finishes. `data` is only valid during the call.
using HttpAsyncCallback = std::function<void(bool ok, const HttpResponse &response, const uint8_t *data, size_t len)>;

namespace Http {

/**
 * Keeps connections open between requests to the same host so that many small requests don't each pay for a new TCP and TLS handshake.
 * Not thread-safe: use one Session per thread.
 */
class SE_EXPORT Session {
  public:
    Session();
    ~Session();
    Session(const Session &) = delete;
    Session &operator=(const Session &) = delete;

    bool get(const std::string &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options = {});
    bool get(const std::string &url, std::string &body, HttpResponse &response, const HttpOptions &options = {});

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/**
 * Starts a GET request and returns without waiting for it to finish.
 * On WASM this is non-blocking (browser fetch); on other platforms it
 * performs the request synchronously and invokes the callback before returning.
 */
SE_EXPORT void getAsync(const std::string &url, HttpAsyncCallback callback, const HttpOptions &options = {});

SE_EXPORT bool get(const std::string &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options = {});

SE_EXPORT bool get(const std::string &url, std::string &body, HttpResponse &response, const HttpOptions &options = {});

} // namespace Http
#endif