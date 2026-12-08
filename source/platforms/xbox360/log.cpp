#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <log.hpp>
#include <os.hpp>
#include <platforms/xbox360/diagnostics.hpp>
#include <runtime/udp_trace.hpp>
#include <stdexcept>
#include <xsdk/log.h>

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

#ifdef SE_TRACE_LOG_HOST
#ifndef SE_TRACE_LOG_PORT
#define SE_TRACE_LOG_PORT 18194
#endif
#ifdef SE_TRACE_AGGREGATE_ONLY
constexpr bool kDefaultAggregateOnly = true;
#else
constexpr bool kDefaultAggregateOnly = false;
#endif
#ifdef SE_SMART_TEXTURES
constexpr bool kSmartTexturesCompiled = true;
#else
constexpr bool kSmartTexturesCompiled = false;
#endif
#ifdef SE_EXPERIMENTAL_TEXTURE_DEBUG_CONFIG
constexpr bool kDebugConfigCompiled = true;
#else
constexpr bool kDebugConfigCompiled = false;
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

void writeDiagnostic(const char *level,
                     const std::string &message,
                     se::telemetry::UdpTraceLevel udpLevel = se::telemetry::UdpTraceLevel::Log) {
    snprintf(diagnosticLastMessage, sizeof diagnosticLastMessage, "%s: %s", level, message.c_str());
    xsdk_log_write("%s: %s", level, message.c_str());
#ifdef SE_TRACE_LOG_HOST
    g_udpTraceClient.sendLog(udpLevel, telemetryMonotonicMs(), message.c_str());
#else
    (void)udpLevel;
#endif
    if (!diagnosticFile) return;
    errno = 0;
    const bool written = fprintf(diagnosticFile, "%s: %s\n", level, message.c_str()) >= 0;
    if (!written || fflush(diagnosticFile) != 0) {
        diagnosticError = errno ? errno : EIO;
        fclose(diagnosticFile);
        diagnosticFile = nullptr;
        return;
    }
    ++diagnosticLines;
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
            if (diagnosticFile) return; // The first line must also flush successfully.
        } else diagnosticError = errno ? errno : EIO;
        diagnosticPath = nullptr;
        const size_t used = strlen(diagnosticOpenErrors);
        snprintf(diagnosticOpenErrors + used, sizeof diagnosticOpenErrors - used, "%.*s errno=%d; ",
                 static_cast<int>(strchr(path, ':') - path), path, diagnosticError);
    }
    Log::logWarning(std::string("No engine diagnostic file: ") + diagnosticOpenErrors);
}
void Xbox360Diagnostics::close() {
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
        throw std::runtime_error(message);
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
                g_activeAggregate, kSmartTexturesCompiled, kDebugConfigCompiled, kTelemetryBuildHash) > 0) {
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
