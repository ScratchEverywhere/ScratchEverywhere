#if defined(ENABLE_DOWNLOAD) || defined(ENABLE_CLOUDVARS)
#include <net/http.hpp>
#include <net/stream.hpp>
#include <socket.hpp>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <memory>

namespace {

std::string toLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t");
    return s.substr(a, b - a + 1);
}

bool parseSize(const std::string &text, unsigned base, size_t &size) {
    if (text.empty()) return false;
    size = 0;
    for (unsigned char c : text) {
        unsigned digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                      : c >= 'A' && c <= 'F'   ? c - 'A' + 10
                                                                               : base;
        if (digit >= base || size > (std::numeric_limits<size_t>::max() - digit) / base) return false;
        size = size * base + digit;
    }
    return true;
}

class Reader {
  public:
    Reader(NetStream &stream, int timeoutMs) : stream(stream), timeoutMs(timeoutMs) {}

    bool readLine(std::string &line, size_t maxLen = 16384) {
        line.clear();
        for (;;) {
            while (pos < len) {
                char c = buf[pos++];
                if (c == '\n') {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    return true;
                }
                line += c;
                if (line.size() > maxLen) return false;
            }
            if (!fill()) return false;
        }
    }

    bool readBody(size_t n, const HttpSink &sink) {
        while (n > 0) {
            if (pos == len && !fill()) return false;
            size_t chunk = std::min(n, len - pos);
            if (!sink(reinterpret_cast<const uint8_t *>(buf) + pos, chunk)) {
                aborted = true;
                return false;
            }
            pos += chunk;
            n -= chunk;
        }
        return true;
    }

    bool readUntilClose(const HttpSink &sink) {
        for (;;) {
            if (pos < len) {
                if (!sink(reinterpret_cast<const uint8_t *>(buf) + pos, len - pos)) {
                    aborted = true;
                    return false;
                }
                pos = len;
            }
            if (!fill()) return eof;
        }
    }

    bool consume(size_t n) {
        while (n > 0) {
            if (pos == len && !fill()) return false;
            size_t chunk = std::min(n, len - pos);
            pos += chunk;
            n -= chunk;
        }
        return true;
    }

    bool aborted = false;
    bool eof = false;

  private:
    bool fill() {
        int r = stream.read(buf, sizeof(buf), timeoutMs);
        if (r <= 0) {
            eof = r == 0;
            return false;
        }
        pos = 0;
        len = (size_t)r;
        return true;
    }

    NetStream &stream;
    int timeoutMs;
    char buf[4096];
    size_t pos = 0, len = 0;
};

bool readChunked(Reader &reader, const HttpSink &sink) {
    std::string line;
    for (;;) {
        if (!reader.readLine(line)) return false;
        size_t semi = line.find(';');
        std::string hex = trim(line.substr(0, semi));
        size_t size;
        if (!parseSize(hex, 16, size)) return false;

        if (size == 0) {
            do {
                if (!reader.readLine(line)) return false;
            } while (!line.empty());
            return true;
        }

        if (!reader.readBody(size, sink)) return false;
        if (!reader.readLine(line) || !line.empty()) return false;
    }
}

enum class Result { Done,
                    Redirect,
                    Failed };

constexpr int cancelPollMs = 250;
constexpr size_t maxPooledStreams = 4;

using Pool = std::map<std::string, std::unique_ptr<NetStream>>;

Result request(NetStream &stream, bool reused, bool keepAlive, const NetUrl &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options, std::string &location, bool &stale, bool &keep) {
    stale = false;
    keep = false;

    std::string req = options.method + " " + url.path + " HTTP/1.1\r\n";
    req += "Host: " + url.hostHeader() + "\r\n";
    req += "User-Agent: " + options.userAgent + "\r\n";
    req += "Accept: */*\r\n";
    req += keepAlive ? "Connection: keep-alive\r\n" : "Connection: close\r\n";
    for (const auto &h : options.headers)
        req += h.first + ": " + h.second + "\r\n";
    if (!options.body.empty() || options.method == "POST" || options.method == "PUT" || options.method == "PATCH") {
        req += "Content-Length: " + std::to_string(options.body.size()) + "\r\n";
    }
    req += "\r\n";
    req += options.body;

    if (stream.write(req.data(), req.size(), options.timeoutMs) < 0) {
        stale = reused && !stream.timedOut();
        response.error = "Failed to send request";
        return Result::Failed;
    }

    if (options.cancelled) {
        int waited = 0;
        while (!stream.waitReadable(cancelPollMs)) {
            waited += cancelPollMs;
            if (options.cancelled()) {
                response.error = "Cancelled";
                return Result::Failed;
            }
            if (waited >= options.timeoutMs) {
                response.error = "Timed out waiting for response";
                return Result::Failed;
            }
        }
    }

    Reader reader(stream, options.timeoutMs);
    std::string line;
    if (!reader.readLine(line)) {
        stale = reused && !stream.timedOut();
        response.error = stream.timedOut() ? "Timed out waiting for response" : "Connection closed before response";
        return Result::Failed;
    }
    const bool http11 = line.compare(0, 8, "HTTP/1.1") == 0;

    if (line.compare(0, 5, "HTTP/") != 0) {
        response.error = "Malformed status line";
        return Result::Failed;
    }
    size_t sp = line.find(' ');
    if (sp == std::string::npos) {
        response.error = "Malformed status line";
        return Result::Failed;
    }
    {
        const char *begin = line.c_str() + sp + 1;
        const char *end = line.c_str() + line.size();
        int status = 0;
        auto [ptr, ec] = std::from_chars(begin, end, status);
        if (ec != std::errc() || status < 100 || status > 599) {
            response.error = "Malformed status line";
            return Result::Failed;
        }
        response.status = status;
    }
    response.headers.clear();

    for (;;) {
        if (!reader.readLine(line)) {
            response.error = "Malformed headers";
            return Result::Failed;
        }
        if (line.empty()) break;
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string name = toLower(trim(line.substr(0, colon)));
        std::string value = trim(line.substr(colon + 1));
        auto it = response.headers.find(name);
        if (it != response.headers.end()) {
            it->second += ", " + value;
        } else {
            response.headers[name] = value;
        }
    }

    int status = response.status;
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        auto loc = response.headers.find("location");
        if (loc != response.headers.end() && !loc->second.empty()) {
            location = loc->second;
            return Result::Redirect;
        }
    }

    if (!options.acceptErrorStatus && (status < 200 || status >= 300)) {
        response.error = "HTTP " + std::to_string(status);
        return Result::Failed;
    }

    const auto connection = response.headers.find("connection");
    const bool reusable = keepAlive && http11 && (connection == response.headers.end() || toLower(connection->second).find("close") == std::string::npos);

    if (options.method == "HEAD" || status == 204 || status == 304 || (status >= 100 && status < 200)) {
        keep = reusable;
        return Result::Done;
    }

    bool ok;
    auto te = response.headers.find("transfer-encoding");
    auto cl = response.headers.find("content-length");
    if (te != response.headers.end() && toLower(te->second).find("chunked") != std::string::npos) {
        ok = readChunked(reader, sink);
    } else if (cl != response.headers.end()) {
        size_t n;
        if (!parseSize(cl->second, 10, n)) {
            response.error = "Bad Content-Length";
            return Result::Failed;
        }
        ok = reader.readBody(n, sink);
    } else {
        ok = reader.readUntilClose(sink);
    }
    keep = reusable && ok && (te != response.headers.end() || cl != response.headers.end());

    if (!ok) {
        response.error = reader.aborted ? "Aborted" : stream.timedOut() ? "Timed out during transfer"
                                                                        : "Connection lost during transfer";
        return Result::Failed;
    }
    return Result::Done;
}

Result requestOnce(Pool *pool, const NetUrl &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options, std::string &location) {
    if (options.cancelled && options.cancelled()) {
        response.error = "Cancelled";
        return Result::Failed;
    }

    const std::string key = url.scheme + "://" + url.hostHeader();
    std::unique_ptr<NetStream> stream;
    bool reused = false;
    if (pool) {
        const auto found = pool->find(key);
        if (found != pool->end()) {
            stream = std::move(found->second);
            pool->erase(found);
            reused = true;
        }
    }

    for (int attempt = 0;; attempt++) {
        if (!stream) {
            stream = std::make_unique<NetStream>();
            reused = false;
            if (!stream->open(url, std::min(options.timeoutMs, 15000))) {
                response.error = "Could not connect to " + url.host + ": " + stream->error();
                return Result::Failed;
            }
        }

        bool stale = false, keep = false;
        const Result result = request(*stream, reused, pool != nullptr, url, sink, response, options, location, stale, keep);
        if (result == Result::Failed && stale && attempt == 0) {
            stream.reset();
            response.status = 0;
            response.headers.clear();
            response.error.clear();
            continue;
        }
        if (pool && keep && result == Result::Done) {
            if (pool->size() >= maxPooledStreams) pool->erase(pool->begin());
            (*pool)[key] = std::move(stream);
        }
        return result;
    }
}

bool fetch(Pool *pool, const std::string &urlStr, const HttpSink &sink, HttpResponse &response, const HttpOptions &options) {
    response = HttpResponse();

    NetUrl url;
    if (!NetUrl::parse(urlStr, url) || (url.scheme != "http" && url.scheme != "https")) {
        response.error = "Unsupported or invalid URL";
        return false;
    }

    bool success = false;
    HttpOptions currentOptions = options;
    for (int redirects = 0;; redirects++) {
        response.finalUrl = url.scheme + "://" + url.hostHeader() + url.path;
        std::string location;
        Result r = requestOnce(pool, url, sink, response, currentOptions, location);
        if (r == Result::Done) {
            success = true;
            break;
        }
        if (r == Result::Failed) break;

        if (redirects >= options.maxRedirects) {
            response.error = "Too many redirects";
            break;
        }
        if (response.status == 303 || ((response.status == 301 || response.status == 302) && currentOptions.method == "POST")) {
            if (currentOptions.method != "HEAD") currentOptions.method = "GET";
            currentOptions.body.clear();
            for (auto it = currentOptions.headers.begin(); it != currentOptions.headers.end();) {
                const std::string name = toLower(it->first);
                it = (name == "content-type" || name == "content-length") ? currentOptions.headers.erase(it) : it + 1;
            }
        }

        bool ok;
        const NetUrl next = url.resolve(location, &ok);
        if (!ok || (next.scheme != "http" && next.scheme != "https")) {
            response.error = "Bad redirect target";
            break;
        }
        if (url.secure() && !next.secure()) {
            response.error = "Refusing HTTPS redirect to plaintext HTTP";
            break;
        }
        url = next;
    }
    return success;
}

} // namespace

struct Http::Session::Impl {
    Pool pool;
    bool networkReady = false;
};

Http::Session::Session() : impl(std::make_unique<Impl>()) {
    impl->networkReady = SE_Socket::init();
}

Http::Session::~Session() {
    impl->pool.clear();
    if (impl->networkReady) SE_Socket::deinit();
}

bool Http::Session::get(const std::string &url, const HttpSink &sink, HttpResponse &response, const HttpOptions &options) {
    if (!impl->networkReady) {
        response = HttpResponse();
        response.error = "Network unavailable";
        return false;
    }
    return fetch(&impl->pool, url, sink, response, options);
}

bool Http::Session::get(const std::string &url, std::string &body, HttpResponse &response, const HttpOptions &options) {
    body.clear();
    return get(
        url, [&body](const uint8_t *data, size_t len) {
            body.append(reinterpret_cast<const char *>(data), len);
            return true;
        },
        response, options);
}

bool Http::get(const std::string &urlStr, const HttpSink &sink, HttpResponse &response, const HttpOptions &options) {
    if (!SE_Socket::init()) {
        response = HttpResponse();
        response.error = "Network unavailable";
        return false;
    }
    const bool success = fetch(nullptr, urlStr, sink, response, options);
    SE_Socket::deinit();
    return success;
}

void Http::getAsync(const std::string &url, HttpAsyncCallback callback, const HttpOptions &options) {
    std::string body;
    HttpResponse response;
    bool ok = Http::get(url, body, response, options);
    if (callback) callback(ok, response, reinterpret_cast<const uint8_t *>(body.data()), body.size());
}

bool Http::get(const std::string &url, std::string &body, HttpResponse &response, const HttpOptions &options) {
    body.clear();
    return Http::get(
        url, [&body](const uint8_t *data, size_t len) {
            body.append(reinterpret_cast<const char *>(data), len);
            return true;
        },
        response, options);
}
#endif