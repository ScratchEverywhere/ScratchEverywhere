#ifdef ENABLE_DOWNLOAD

#include <net/http.hpp>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <emscripten.h>
#include <emscripten/fetch.h>
#include <memory>
#include <vector>

namespace {

// Browsers have no raw TCP sockets, so on WASM the HTTP layer is backed by the
// browser's fetch API instead of SE_Socket + TLS. Redirects, TLS and the
// User-Agent header are all handled (or restricted) by the browser itself.

struct FetchContext {
    HttpAsyncCallback callback;
    std::string url;
};

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

void readHeaders(emscripten_fetch_t *fetch, HttpResponse &response) {
    size_t length = emscripten_fetch_get_response_headers_length(fetch);
    if (length == 0) return;

    std::string raw(length + 1, '\0');
    emscripten_fetch_get_response_headers(fetch, &raw[0], raw.size());

    char **unpacked = emscripten_fetch_unpack_response_headers(raw.c_str());
    if (!unpacked) return;
    for (int i = 0; unpacked[i] != nullptr && unpacked[i + 1] != nullptr; i += 2) {
        std::string name = toLower(unpacked[i]);
        std::string value = unpacked[i + 1];
        auto it = response.headers.find(name);
        if (it != response.headers.end()) {
            it->second += ", " + value;
        } else {
            response.headers[name] = value;
        }
    }
    emscripten_fetch_free_unpacked_response_headers(unpacked);
}

void onFetchDone(emscripten_fetch_t *fetch) {
    std::unique_ptr<FetchContext> ctx(static_cast<FetchContext *>(fetch->userData));

    HttpResponse response;
    response.finalUrl = ctx->url;
    response.status = fetch->status;
    readHeaders(fetch, response);

    bool ok = false;
    if (fetch->status == 0) {
        response.error = "Network error (offline, blocked by CORS or timed out)";
    } else if (fetch->status < 200 || fetch->status >= 300) {
        response.error = "HTTP " + std::to_string(fetch->status);
    } else {
        ok = true;
    }

    if (ctx->callback) {
        ctx->callback(ok, response, reinterpret_cast<const uint8_t *>(fetch->data), fetch->data ? (size_t)fetch->numBytes : 0);
    }
    emscripten_fetch_close(fetch);
}

} // namespace

void Http::getAsync(const std::string &url, HttpAsyncCallback callback, const HttpOptions &options) {
    auto fail = [&](const std::string &error) {
        HttpResponse response;
        response.finalUrl = url;
        response.error = error;
        if (callback) callback(false, response, nullptr, 0);
    };

    if (url.compare(0, 7, "http://") != 0 && url.compare(0, 8, "https://") != 0) {
        fail("Unsupported or invalid URL");
        return;
    }

    // requestHeaders is a null-terminated array of alternating names and values.
    std::vector<const char *> headers;
    for (const auto &h : options.headers) {
        headers.push_back(h.first.c_str());
        headers.push_back(h.second.c_str());
    }
    headers.push_back(nullptr);

    auto *ctx = new FetchContext{std::move(callback), url};

    emscripten_fetch_attr_t attr;
    emscripten_fetch_attr_init(&attr);
    strcpy(attr.requestMethod, "GET");
    attr.attributes = EMSCRIPTEN_FETCH_LOAD_TO_MEMORY;
    attr.timeoutMSecs = (unsigned long)options.timeoutMs;
    attr.userData = ctx;
    attr.onsuccess = onFetchDone;
    attr.onerror = onFetchDone;
    if (headers.size() > 1) attr.requestHeaders = headers.data();

    if (!emscripten_fetch(&attr, url.c_str())) {
        HttpAsyncCallback cb = std::move(ctx->callback);
        delete ctx;
        HttpResponse response;
        response.finalUrl = url;
        response.error = "fetch failed to start";
        if (cb) cb(false, response, nullptr, 0);
    }
}

bool Http::get(const std::string &url, const HttpSink &, HttpResponse &response, const HttpOptions &) {
    response.finalUrl = url;
    response.error = "Synchronous HTTP requests are not available in the browser";
    return false;
}

bool Http::get(const std::string &url, std::string &, HttpResponse &response, const HttpOptions &) {
    response.finalUrl = url;
    response.error = "Synchronous HTTP requests are not available in the browser";
    return false;
}

struct Http::Session::Impl {};

Http::Session::Session() = default;
Http::Session::~Session() = default;

bool Http::Session::get(const std::string &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options) {
    return Http::get(url, sink, response, options);
}

bool Http::Session::get(const std::string &url, std::string &body, HttpResponse &response, const HttpOptions &options) {
    return Http::get(url, body, response, options);
}

#endif
