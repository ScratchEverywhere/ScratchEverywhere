#include "runtime/udp_trace.hpp"

#include <cstdio>
#include <cstring>

#if defined(__XBOX360__) || defined(SE_UDP_TRACE_ENABLE_POSIX)
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace se::telemetry {

namespace {

bool startsWith(const char *str, const char *prefix) {
    if (!str || !prefix) return false;
    const size_t n = std::strlen(prefix);
    return std::strncmp(str, prefix, n) == 0;
}

bool validSocketOps(const UdpSocketOps &ops) {
    return ops.openUdpSocket && ops.configureNonBlocking && ops.sendToIpv4 && ops.closeSocket;
}

#if defined(__XBOX360__) || defined(SE_UDP_TRACE_ENABLE_POSIX)
int posixOpenUdp(void *) {
    return ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
}

bool posixSetNonBlocking(void *, int fd) {
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags < 0) {
        return ::fcntl(fd, F_SETFL, O_NONBLOCK) == 0;
    }
    return ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

ssize_t posixSendToIpv4(void *,
                        int fd,
                        const void *data,
                        size_t length,
                        uint32_t ipv4NetOrder,
                        uint16_t portHostOrder) {
    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    const uint8_t portBytes[2] = {
        static_cast<uint8_t>((portHostOrder >> 8) & 0xFFu),
        static_cast<uint8_t>(portHostOrder & 0xFFu),
    };
    std::memcpy(&dst.sin_port, portBytes, sizeof(portBytes));
    std::memcpy(&dst.sin_addr.s_addr, &ipv4NetOrder, sizeof(ipv4NetOrder));
    return ::sendto(fd, data, length, 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
}

void posixCloseSocket(void *, int fd) {
    ::close(fd);
}
#endif

} // namespace

#if defined(__XBOX360__) || defined(SE_UDP_TRACE_ENABLE_POSIX)
UdpSocketOps defaultPosixSocketOps() {
    UdpSocketOps ops{};
    ops.openUdpSocket = &posixOpenUdp;
    ops.configureNonBlocking = &posixSetNonBlocking;
    ops.sendToIpv4 = &posixSendToIpv4;
    ops.closeSocket = &posixCloseSocket;
    ops.ctx = nullptr;
    return ops;
}
#endif

const char *udpTracePrefix(UdpTraceLevel level) {
    switch (level) {
        case UdpTraceLevel::Log:
            return "<LOG>";
        case UdpTraceLevel::Warning:
            return "<WARN>";
        case UdpTraceLevel::Error:
            return "<ERR>";
        case UdpTraceLevel::Critical:
            return "<CRIT>";
        case UdpTraceLevel::Fatal:
            return "<FATAL>";
        case UdpTraceLevel::Raw:
            return "";
    }
    return "<LOG>";
}

bool parseIpv4Literal(const char *ipStr, uint32_t *outNetOrder) {
    if (!ipStr || ipStr[0] == '\0') return false;
    uint8_t octets[4] = {};
    size_t octetIdx = 0;
    const char *p = ipStr;
    while (*p != '\0') {
        if (octetIdx >= 4) return false;
        if (*p < '0' || *p > '9') return false;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return false; // Reject leading zeros
        unsigned val = 0;
        unsigned digits = 0;
        while (*p >= '0' && *p <= '9') {
            val = val * 10u + static_cast<unsigned>(*p - '0');
            if (++digits > 3 || val > 255u) return false;
            ++p;
        }
        octets[octetIdx++] = static_cast<uint8_t>(val);
        if (*p == '.') {
            if (octetIdx >= 4 || p[1] == '\0') return false;
            ++p;
        } else if (*p != '\0') {
            return false;
        }
    }
    if (octetIdx != 4) return false;
    // Match cmake validation: unicast IPv4 only (disallow 0.x.x.x and >= 224.x.x.x).
    if (octets[0] == 0u || octets[0] >= 224u) return false;
    if (outNetOrder) {
        std::memcpy(outNetOrder, octets, sizeof(octets));
    }
    return true;
}

bool formatUdpTracePacket(char *buffer,
                          size_t capacity,
                          uint32_t sequence,
                          uint64_t tickMs,
                          const char *prefix,
                          const char *message,
                          size_t *outLength,
                          bool *outTruncated) {
    if (!buffer || capacity < 2) {
        if (outLength) *outLength = 0;
        if (outTruncated) *outTruncated = false;
        return false;
    }
    const char *safePrefix = prefix ? prefix : "";
    const char *safeMsg = message ? message : "";
    const int needed = std::snprintf(buffer, capacity, "<SE-UDP seq=%u tick=%llu> %s %s",
                                     static_cast<unsigned>(sequence),
                                     static_cast<unsigned long long>(tickMs),
                                     safePrefix,
                                     safeMsg);
    if (needed <= 0) {
        buffer[0] = '\0';
        if (outLength) *outLength = 0;
        if (outTruncated) *outTruncated = false;
        return false;
    }
    const bool truncated = static_cast<size_t>(needed) >= capacity;
    const size_t len = truncated ? (capacity - 1) : static_cast<size_t>(needed);
    buffer[len] = '\0';
    if (outLength) *outLength = len;
    if (outTruncated) *outTruncated = truncated;
    return true;
}

bool isAggregateTelemetryMessage(UdpTraceLevel level, const char *message) {
    if (level == UdpTraceLevel::Error || level == UdpTraceLevel::Critical || level == UdpTraceLevel::Fatal) {
        return true;
    }
    if (!message || message[0] == '\0') return false;
    return startsWith(message, "[TexMgr:") ||
           startsWith(message, "[XenosStats:") ||
           startsWith(message, "[Telemetry]") ||
           startsWith(message, "[Telemetry:") ||
           startsWith(message, "[PROJECT]") ||
           startsWith(message, "Detected RAM:") ||
           startsWith(message, "Runtime:") ||
           startsWith(message, "[jit] backend") ||
           startsWith(message, "Renderer_Xbox360:") ||
           startsWith(message, "Xbox 360 ");
}

size_t formatTelemetryStartBanner(char *buffer,
                                  size_t capacity,
                                  const char *platform,
                                  const char *host,
                                  uint16_t port,
                                  bool aggregateOnly,
                                  bool smartTextures,
                                  bool debugConfig,
                                  const char *buildHash) {
    if (!buffer || capacity == 0) return 0;
    const int n = std::snprintf(
        buffer,
        capacity,
        "[Telemetry] platform=%s host=%s port=%u mode=%s smartTex=%d dbgCfg=%d build=%s",
        platform ? platform : "unknown",
        host ? host : "",
        static_cast<unsigned>(port),
        aggregateOnly ? "aggregate" : "detailed",
        smartTextures ? 1 : 0,
        debugConfig ? 1 : 0,
        (buildHash && buildHash[0]) ? buildHash : "unknown");
    if (n <= 0) {
        buffer[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(n) < capacity ? static_cast<size_t>(n) : (capacity - 1);
}

size_t formatTelemetrySummaryBanner(char *buffer,
                                    size_t capacity,
                                    const char *platform,
                                    const UdpTraceStats &stats) {
    if (!buffer || capacity == 0) return 0;
    const int n = std::snprintf(
        buffer,
        capacity,
        "[Telemetry:summary] platform=%s attempted=%llu sent=%llu err=%llu filtered=%llu trunc=%llu openFail=%llu reinits=%llu",
        platform ? platform : "unknown",
        static_cast<unsigned long long>(stats.packetsAttempted),
        static_cast<unsigned long long>(stats.packetsSent),
        static_cast<unsigned long long>(stats.sendErrors),
        static_cast<unsigned long long>(stats.aggregateFiltered),
        static_cast<unsigned long long>(stats.truncatedPackets),
        static_cast<unsigned long long>(stats.openFailures),
        static_cast<unsigned long long>(stats.reinitCount));
    if (n <= 0) {
        buffer[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(n) < capacity ? static_cast<size_t>(n) : (capacity - 1);
}

UdpTraceClient::UdpTraceClient(UdpSocketOps ops) : ops_(ops) {}

UdpTraceClient::~UdpTraceClient() {
    close();
}

void UdpTraceClient::setSocketOps(UdpSocketOps ops) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (socketFd_ >= 0 && validSocketOps(ops_)) {
        ops_.closeSocket(ops_.ctx, socketFd_);
        socketFd_ = -1;
        stats_.socketOpen = false;
    }
    ops_ = ops;
}

void UdpTraceClient::setAggregateOnly(bool aggregateOnly) {
    std::lock_guard<std::mutex> lock(mutex_);
    aggregateOnly_ = aggregateOnly;
}

bool UdpTraceClient::isAggregateOnly() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return aggregateOnly_;
}

bool UdpTraceClient::init(const UdpTraceConfig &config) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (socketFd_ >= 0) return true;

    uint32_t netIp = 0;
    if (!parseIpv4Literal(config.host, &netIp) || config.port == 0) {
        ++stats_.openFailures;
        return false;
    }

    if (!validSocketOps(ops_)) {
#if defined(__XBOX360__) || defined(SE_UDP_TRACE_ENABLE_POSIX)
        ops_ = defaultPosixSocketOps();
#else
        ++stats_.openFailures;
        return false;
#endif
    }

    const int candidate = ops_.openUdpSocket(ops_.ctx);
    if (candidate < 0) {
        ++stats_.openFailures;
        return false;
    }
    if (!ops_.configureNonBlocking(ops_.ctx, candidate)) {
        ops_.closeSocket(ops_.ctx, candidate);
        ++stats_.openFailures;
        return false;
    }

    destIpv4NetOrder_ = netIp;
    destPortHostOrder_ = config.port;
    aggregateOnly_ = config.aggregateOnly;
    socketFd_ = candidate;
    stats_.socketOpen = true;
    ++stats_.reinitCount;
    return true;
}

bool UdpTraceClient::isOpen() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return socketFd_ >= 0;
}

void UdpTraceClient::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (socketFd_ >= 0 && validSocketOps(ops_)) {
        ops_.closeSocket(ops_.ctx, socketFd_);
    }
    socketFd_ = -1;
    stats_.socketOpen = false;
}

bool UdpTraceClient::sendLog(UdpTraceLevel level, uint64_t tickMs, const char *message) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (socketFd_ < 0) return false;
    if (aggregateOnly_ && !isAggregateTelemetryMessage(level, message)) {
        ++stats_.aggregateFiltered;
        return false;
    }

    char packet[kUdpTraceMaxPacketBuffer];
    size_t length = 0;
    bool truncated = false;
    const uint32_t seq = nextSequence_++;
    if (!formatUdpTracePacket(packet, sizeof(packet), seq, tickMs, udpTracePrefix(level), message, &length, &truncated)) {
        ++stats_.sendErrors;
        return false;
    }

    ++stats_.packetsAttempted;
    if (truncated) ++stats_.truncatedPackets;

    const ssize_t sent = ops_.sendToIpv4(ops_.ctx, socketFd_, packet, length, destIpv4NetOrder_, destPortHostOrder_);
    if (sent < 0 || static_cast<size_t>(sent) != length) {
        ++stats_.sendErrors;
        return false;
    }
    ++stats_.packetsSent;
    return true;
}

UdpTraceStats UdpTraceClient::stats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return stats_;
}

uint32_t UdpTraceClient::nextSequence() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return nextSequence_;
}

} // namespace se::telemetry
