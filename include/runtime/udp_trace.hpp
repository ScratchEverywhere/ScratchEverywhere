#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <sys/types.h>

namespace se::telemetry {

constexpr size_t kUdpTraceMaxPacketBuffer = 1024;
constexpr size_t kUdpTraceMaxPayloadBytes = 1023;
constexpr uint16_t kUdpTraceDefaultPort = 18194;

enum class UdpTraceLevel : uint8_t {
    Log = 0,
    Warning = 1,
    Error = 2,
    Critical = 3,
    Fatal = 4,
    Raw = 5,
};

struct UdpTraceStats {
    uint64_t packetsAttempted = 0;
    uint64_t packetsSent = 0;
    uint64_t sendErrors = 0;
    uint64_t aggregateFiltered = 0;
    uint64_t truncatedPackets = 0;
    uint64_t openFailures = 0;
    uint64_t reinitCount = 0;
    bool socketOpen = false;
};

struct UdpSocketOps {
    int (*openUdpSocket)(void *ctx) = nullptr;
    bool (*configureNonBlocking)(void *ctx, int fd) = nullptr;
    ssize_t (*sendToIpv4)(void *ctx,
                          int fd,
                          const void *data,
                          size_t length,
                          uint32_t ipv4NetOrder,
                          uint16_t portHostOrder) = nullptr;
    void (*closeSocket)(void *ctx, int fd) = nullptr;
    void *ctx = nullptr;
};

struct UdpTraceConfig {
    const char *host = nullptr;
    uint16_t port = kUdpTraceDefaultPort;
    bool aggregateOnly = false;
};

const char *udpTracePrefix(UdpTraceLevel level);

bool parseIpv4Literal(const char *ipStr, uint32_t *outNetOrder = nullptr);

bool formatUdpTracePacket(char *buffer,
                          size_t capacity,
                          uint32_t sequence,
                          uint64_t tickMs,
                          const char *prefix,
                          const char *message,
                          size_t *outLength = nullptr,
                          bool *outTruncated = nullptr);

bool isAggregateTelemetryMessage(UdpTraceLevel level, const char *message);

size_t formatTelemetryStartBanner(char *buffer,
                                  size_t capacity,
                                  const char *platform,
                                  const char *host,
                                  uint16_t port,
                                  bool aggregateOnly,
                                  bool smartTextures,
                                  bool debugConfig,
                                  const char *buildHash);

size_t formatTelemetrySummaryBanner(char *buffer,
                                    size_t capacity,
                                    const char *platform,
                                    const UdpTraceStats &stats);

#if defined(__XBOX360__) || defined(SE_UDP_TRACE_ENABLE_POSIX)
UdpSocketOps defaultPosixSocketOps();
#endif

/**
 * Shared bounded non-blocking UDP trace transport state machine.
 * Uses stack-only packet formatting on send paths and never queues unboundedly
 * or blocks callers when the network or host collector is unreachable.
 */
class UdpTraceClient {
  public:
    explicit UdpTraceClient(UdpSocketOps ops = {});
    ~UdpTraceClient();

    UdpTraceClient(const UdpTraceClient &) = delete;
    UdpTraceClient &operator=(const UdpTraceClient &) = delete;

    void setSocketOps(UdpSocketOps ops);
    void setAggregateOnly(bool aggregateOnly);
    bool isAggregateOnly() const;

    bool init(const UdpTraceConfig &config);
    bool isOpen() const;
    void close();

    bool sendLog(UdpTraceLevel level, uint64_t tickMs, const char *message);
    UdpTraceStats stats() const;
    uint32_t nextSequence() const;

  private:
    UdpSocketOps ops_{};
    mutable std::mutex mutex_{};
    int socketFd_ = -1;
    uint32_t destIpv4NetOrder_ = 0;
    uint16_t destPortHostOrder_ = kUdpTraceDefaultPort;
    uint32_t nextSequence_ = 0;
    bool aggregateOnly_ = false;
    UdpTraceStats stats_{};
};

} // namespace se::telemetry
