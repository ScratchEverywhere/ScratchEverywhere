#include <cerrno>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <log.hpp>
#include <mutex>
#include <new>
#include <os.hpp>
#include <platforms/xbox360/diagnostics.hpp>
#include <runtime/udp_trace.hpp>
#include <stdexcept>
#include <string>
#include <thread>
#include <xsdk/log.h>
#include <xsdk/thread.h>

#ifdef SE_TRACE_LOG_HOST
#include <time.h>
#if defined(__has_include)
#if __has_include("version_config.h")
#include "version_config.h"
#endif
#endif
#endif

namespace {
FILE *diagnosticFile = nullptr;
const char *diagnosticPath = nullptr;
int diagnosticError = 0;
uint32_t diagnosticLines = 0;
char diagnosticOpenErrors[192] = {};
char diagnosticLastMessage[160] = {};

// A write to the console's disk can stall its caller for a third of a second (xsdk docs/HARDWARE.md,
// "The log's file grows a unit at a time"), so a thread of its own writes the lines the game logs.
constexpr uint32_t kWriterHardwareThread = 5;
constexpr size_t kMaxPendingBytes = 256 * 1024;
std::mutex logMutex;  // Guards the queue.
std::mutex fileMutex; // Guards the files and the diagnostic state. Never taken while holding logMutex.
std::condition_variable logQueued;
std::condition_variable logWritten;
std::string pendingLines; // Lines separated by '\0'.
uint64_t queuedLines = 0;
uint64_t writtenLines = 0;
uint32_t droppedLines = 0;
bool writerRunning = false;
bool writerStopping = false;
std::thread *writer = nullptr; // Leaked if the title exits without closing the log: destroying a running one aborts.

#ifdef SE_TRACE_LOG_HOST
#ifndef SE_TRACE_LOG_PORT
#define SE_TRACE_LOG_PORT 18194
#endif
#ifdef SE_TRACE_AGGREGATE_ONLY
constexpr bool kDefaultAggregateOnly = true;
#else
constexpr bool kDefaultAggregateOnly = false;
#endif
#ifdef SE_GIT_COMMIT_HASH
constexpr const char *kTelemetryBuildHash = SE_GIT_COMMIT_HASH;
#else
constexpr const char *kTelemetryBuildHash = "unknown";
#endif

se::telemetry::UdpTraceClient g_udpTraceClient;
char g_activeHost[64] = SE_TRACE_LOG_HOST;
uint16_t g_activePort = static_cast<uint16_t>(SE_TRACE_LOG_PORT);
bool g_activeAggregate = kDefaultAggregateOnly;
bool g_bannerEmitted = false;
bool g_inInit = false;
uint64_t g_lastPollAttemptMs = 0;

uint64_t telemetryMonotonicMs() {
    timespec ts{};
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL + static_cast<uint64_t>(ts.tv_nsec / 1000000L);
}

void trimToken(char *s) {
    if (!s) return;
    size_t len = std::strlen(s);
    while (len > 0 && (s[len - 1] == '\r' || s[len - 1] == '\n' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
    size_t start = 0;
    while (s[start] == ' ' || s[start] == '\t')
        ++start;
    if (start > 0) std::memmove(s, s + start, len - start + 1);
}

void loadOptionalUdpOverride() {
    static const char *cfgPaths[] = {
        "game:/scratch-everywhere-xbox360/udp_trace.cfg",
        "game:/udp_trace.cfg",
    };
    FILE *fp = nullptr;
    for (const char *path : cfgPaths) {
        fp = std::fopen(path, "r");
        if (fp) break;
    }
    if (!fp) return;
    char line[192];
    while (std::fgets(line, sizeof(line), fp)) {
        char *hash = std::strchr(line, '#');
        if (hash) *hash = '\0';
        char *eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *key = line;
        char *val = eq + 1;
        trimToken(key);
        trimToken(val);
        if (std::strcmp(key, "host") == 0) {
            if (se::telemetry::parseIpv4Literal(val, nullptr)) {
                std::snprintf(g_activeHost, sizeof(g_activeHost), "%s", val);
            }
        } else if (std::strcmp(key, "port") == 0) {
            const unsigned long parsed = std::strtoul(val, nullptr, 10);
            if (parsed >= 1 && parsed <= 65535) {
                g_activePort = static_cast<uint16_t>(parsed);
            }
        } else if (std::strcmp(key, "aggregate") == 0) {
            g_activeAggregate = (std::strcmp(val, "1") == 0 || std::strcmp(val, "true") == 0);
        } else if (std::strcmp(key, "mode") == 0) {
            if (std::strcmp(val, "aggregate") == 0) g_activeAggregate = true;
            else if (std::strcmp(val, "detailed") == 0 || std::strcmp(val, "all") == 0) g_activeAggregate = false;
        }
    }
    std::fclose(fp);
}
#endif

/// Writes a batch of '\0'-terminated lines to both logs, flushing once at the end.
void writeLines(const std::string &lines) {
    const std::lock_guard<std::mutex> lock(fileMutex);
    errno = 0;
    bool ok = true;
    uint32_t count = 0;
    for (size_t at = 0; at < lines.size(); at += std::strlen(lines.c_str() + at) + 1) {
        const char *line = lines.c_str() + at;
        xsdk_log_write("%s", line);
        if (diagnosticFile && ok) ok = fprintf(diagnosticFile, "%s\n", line) >= 0;
        ++count;
    }
    if (!diagnosticFile) return;
    if (!ok || fflush(diagnosticFile) != 0) {
        diagnosticError = errno ? errno : EIO;
        fclose(diagnosticFile);
        diagnosticFile = nullptr;
        return;
    }
    diagnosticLines += count;
}

void writerLoop() {
    xsdk_thread_move(kWriterHardwareThread);
    std::unique_lock<std::mutex> lock(logMutex);
    std::string batch;
    for (;;) {
        logQueued.wait(lock, [] { return !pendingLines.empty() || writerStopping; });
        if (pendingLines.empty()) return;
        batch.clear();
        batch.swap(pendingLines);
        const uint64_t last = queuedLines;
        if (droppedLines) {
            batch += "SE WARNING: " + std::to_string(droppedLines) + " log lines dropped, the disk fell behind";
            batch += '\0';
            droppedLines = 0;
        }
        lock.unlock();
        writeLines(batch);
        lock.lock();
        writtenLines = last;
        logWritten.notify_all();
    }
}

/// Queues a line for the writer, or writes it at once while there is none. With wait, returns once it is written.
void queueLine(std::string line, bool wait) {
    line += '\0';
    std::unique_lock<std::mutex> lock(logMutex);
    if (!writerRunning) {
        lock.unlock();
        writeLines(line);
        return;
    }
    if (!wait && pendingLines.size() + line.size() > kMaxPendingBytes) {
        ++droppedLines;
        return;
    }
    pendingLines += line;
    const uint64_t mine = ++queuedLines;
    logQueued.notify_one();
    if (wait) logWritten.wait(lock, [mine] { return writtenLines >= mine; });
}

void writeDiagnostic(const char *level,
                     const std::string &message,
                     se::telemetry::UdpTraceLevel udpLevel = se::telemetry::UdpTraceLevel::Log) {
    {
        const std::lock_guard<std::mutex> lock(logMutex);
        snprintf(diagnosticLastMessage, sizeof diagnosticLastMessage, "%s: %s", level, message.c_str());
    }
#ifdef SE_TRACE_LOG_HOST
    g_udpTraceClient.sendLog(udpLevel, telemetryMonotonicMs(), message.c_str());
#else
    (void)udpLevel;
#endif
    // Errors may be the last thing a title logs, so they reach the disk before the caller goes on.
    const bool wait = udpLevel == se::telemetry::UdpTraceLevel::Error || udpLevel == se::telemetry::UdpTraceLevel::Critical ||
                      udpLevel == se::telemetry::UdpTraceLevel::Fatal;
    queueLine(std::string(level) + ": " + message, wait);
}

void startWriter() {
    const std::lock_guard<std::mutex> lock(logMutex);
    if (writerRunning) return;
    pendingLines.reserve(16 * 1024);
    writerStopping = false;
    writer = new (std::nothrow) std::thread(writerLoop);
    writerRunning = writer != nullptr;
}
void stopWriter() {
    {
        const std::lock_guard<std::mutex> lock(logMutex);
        if (!writerRunning) return;
        writerStopping = true;
        logQueued.notify_one();
    }
    writer->join();
    delete writer;
    writer = nullptr;
    const std::lock_guard<std::mutex> lock(logMutex);
    writerRunning = false;
}
} // namespace

void Xbox360Diagnostics::open() {
    if (diagnosticFile) return;
    // A distinct filename avoids sharing conflicts with the SDK's already-open log.
    // Append and flush each line so diagnostics survive abnormal termination.
    static const char *paths[] = {
        "game:/scratch-xbox360-diagnostic.log",
        "usb:/scratch-xbox360-diagnostic.log",
        "hdd:/scratch-xbox360-diagnostic.log",
    };
    diagnosticPath = nullptr;
    diagnosticError = 0;
    diagnosticLines = 0;
    diagnosticOpenErrors[0] = '\0';
    for (const char *path : paths) {
        errno = 0;
        diagnosticFile = fopen(path, "a");
        if (diagnosticFile) {
            diagnosticPath = path;
            diagnosticError = 0;
            Log::log(std::string("Diagnostic file opened: ") + path);
            if (diagnosticFile) { // The first line must also flush successfully.
                startWriter();
                return;
            }
        } else diagnosticError = errno ? errno : EIO;
        diagnosticPath = nullptr;
        const size_t used = strlen(diagnosticOpenErrors);
        snprintf(diagnosticOpenErrors + used, sizeof diagnosticOpenErrors - used, "%.*s errno=%d; ",
                 static_cast<int>(strchr(path, ':') - path), path, diagnosticError);
    }
    Log::logWarning(std::string("No engine diagnostic file: ") + diagnosticOpenErrors);
    startWriter();
}
void Xbox360Diagnostics::close() {
    stopWriter();
    const std::lock_guard<std::mutex> lock(fileMutex);
    if (diagnosticFile) {
        if (fclose(diagnosticFile) != 0) diagnosticError = errno ? errno : EIO;
        diagnosticFile = nullptr;
    }
}
const char *Xbox360Diagnostics::filePath() { return diagnosticPath; }
int Xbox360Diagnostics::fileError() { return diagnosticError; }
uint32_t Xbox360Diagnostics::linesWritten() { return diagnosticLines; }
const char *Xbox360Diagnostics::openErrors() { return diagnosticOpenErrors; }
const char *Xbox360Diagnostics::lastMessage() { return diagnosticLastMessage; }

void Log::log(std::string message) { writeDiagnostic("SE", message, se::telemetry::UdpTraceLevel::Log); }
void Log::logWarning(std::string message) { writeDiagnostic("SE WARNING", message, se::telemetry::UdpTraceLevel::Warning); }
void Log::logError(std::string message) { writeDiagnostic("SE ERROR", message, se::telemetry::UdpTraceLevel::Error); }
void Log::logCritical(std::string message, bool fatal) {
    writeDiagnostic(fatal ? "SE FATAL" : "SE CRITICAL",
                    message,
                    fatal ? se::telemetry::UdpTraceLevel::Fatal : se::telemetry::UdpTraceLevel::Critical);
    if (fatal) {
        OS::toExit = true;
    }
}
void Log::writeToFile(std::string message) { writeDiagnostic("SE", message, se::telemetry::UdpTraceLevel::Raw); }
void Log::deleteLogFile() {
    // xsdk owns the open title log. Never unlink it underneath the diagnostics writer.
    Log::logWarning("The active xsdk title log cannot be deleted through the engine logger");
}

void Log::initNetworkTrace() {
#ifdef SE_TRACE_LOG_HOST
    if (g_inInit || g_udpTraceClient.isOpen()) return;
    g_inInit = true;
    loadOptionalUdpOverride();
    se::telemetry::UdpTraceConfig cfg{};
    cfg.host = g_activeHost;
    cfg.port = g_activePort;
    cfg.aggregateOnly = g_activeAggregate;
    if (g_udpTraceClient.init(cfg) && !g_bannerEmitted) {
        g_bannerEmitted = true;
        char banner[320];
        if (se::telemetry::formatTelemetryStartBanner(
                banner, sizeof(banner), "xbox360", g_activeHost, g_activePort,
                g_activeAggregate, kTelemetryBuildHash) > 0) {
            writeDiagnostic("SE", banner, se::telemetry::UdpTraceLevel::Log);
        }
    }
    g_inInit = false;
#endif
}

void Log::closeNetworkTrace() {
#ifdef SE_TRACE_LOG_HOST
    if (g_udpTraceClient.isOpen()) {
        const auto st = g_udpTraceClient.stats();
        char summary[320];
        if (se::telemetry::formatTelemetrySummaryBanner(summary, sizeof(summary), "xbox360", st) > 0) {
            writeDiagnostic("SE", summary, se::telemetry::UdpTraceLevel::Log);
        }
    }
    g_udpTraceClient.close();
#endif
}

void Log::pollNetworkTrace() {
#ifdef SE_TRACE_LOG_HOST
    if (g_udpTraceClient.isOpen()) return;
    const uint64_t nowMs = telemetryMonotonicMs();
    if (g_lastPollAttemptMs != 0 && nowMs >= g_lastPollAttemptMs && (nowMs - g_lastPollAttemptMs) < 5000ULL) {
        return;
    }
    g_lastPollAttemptMs = nowMs;
    if (OS::isOnline()) {
        Log::initNetworkTrace();
    }
#endif
}
