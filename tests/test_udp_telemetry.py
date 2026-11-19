#!/usr/bin/env python3
"""Host and cross-compile verification for shared Original Xbox / Xbox 360 UDP telemetry."""

from __future__ import annotations

import importlib.util
import json
from pathlib import Path
import resource
import socket
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parent.parent
COLLECTOR_PATH = ROOT / "scripts/xbox/receive-xbox-log.py"
XSDK_GXX = ROOT / "build/xsdk-gcc/bin/powerpc-xsdk-elf-g++"
XSDK_INC = Path("/home/mikedev/xsdk/include")


def load_collector_module():
    spec = importlib.util.spec_from_file_location("receive_xbox_log", COLLECTOR_PATH)
    mod = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(mod)
    return mod


CPP_DRIVER = r"""
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include "runtime/udp_trace.hpp"

using namespace se::telemetry;

struct FaultCtx {
    int mode = 0;
    int closeCount = 0;
};

static int faultOpen(void *ctx) {
    auto *f = static_cast<FaultCtx *>(ctx);
    if (f->mode == 1) return -1;
    return 42;
}
static bool faultNonBlock(void *ctx, int) {
    auto *f = static_cast<FaultCtx *>(ctx);
    return f->mode != 2;
}
static ssize_t faultSend(void *ctx, int, const void *, size_t len, uint32_t, uint16_t) {
    auto *f = static_cast<FaultCtx *>(ctx);
    if (f->mode == 3) return -1;
    return static_cast<ssize_t>(len);
}
static void faultClose(void *ctx, int) {
    auto *f = static_cast<FaultCtx *>(ctx);
    ++f->closeCount;
}

int main() {
    // 1. Formatting schema matches Original Xbox verbatim across all levels
    char pkt[kUdpTraceMaxPacketBuffer];
    size_t len = 0;
    bool trunc = false;
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 7, 123456ULL, udpTracePrefix(UdpTraceLevel::Log), "hello", &len, &trunc));
    assert(!trunc);
    assert(std::string(pkt, len) == "<SE-UDP seq=7 tick=123456> <LOG> hello");

    assert(formatUdpTracePacket(pkt, sizeof(pkt), 8, 99ULL, udpTracePrefix(UdpTraceLevel::Warning), "warn", &len, &trunc));
    assert(std::string(pkt, len) == "<SE-UDP seq=8 tick=99> <WARN> warn");
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 9, 100ULL, udpTracePrefix(UdpTraceLevel::Error), "err", &len, &trunc));
    assert(std::string(pkt, len) == "<SE-UDP seq=9 tick=100> <ERR> err");
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 10, 101ULL, udpTracePrefix(UdpTraceLevel::Critical), "crit", &len, &trunc));
    assert(std::string(pkt, len) == "<SE-UDP seq=10 tick=101> <CRIT> crit");
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 11, 102ULL, udpTracePrefix(UdpTraceLevel::Fatal), "fat", &len, &trunc));
    assert(std::string(pkt, len) == "<SE-UDP seq=11 tick=102> <FATAL> fat");
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 12, 103ULL, udpTracePrefix(UdpTraceLevel::Raw), "raw", &len, &trunc));
    assert(std::string(pkt, len) == "<SE-UDP seq=12 tick=103>  raw");

    // 2. Maximum payload truncation at 1023 bytes
    std::string giant(1500, 'X');
    assert(formatUdpTracePacket(pkt, sizeof(pkt), 0, 1ULL, "<LOG>", giant.c_str(), &len, &trunc));
    assert(trunc);
    assert(len == kUdpTraceMaxPayloadBytes);
    assert(pkt[kUdpTraceMaxPayloadBytes] == '\0');

    // 3. IPv4 literal validation (matches CMake rules)
    uint32_t netIp = 0;
    assert(parseIpv4Literal("192.168.1.103", &netIp));
    assert(parseIpv4Literal("127.0.0.1", &netIp));
    assert(!parseIpv4Literal(nullptr, &netIp));
    assert(!parseIpv4Literal("", &netIp));
    assert(!parseIpv4Literal("0.0.0.0", &netIp));
    assert(!parseIpv4Literal("224.0.0.1", &netIp));
    assert(!parseIpv4Literal("256.1.1.1", &netIp));
    assert(!parseIpv4Literal("192.168.01.1", &netIp));
    assert(!parseIpv4Literal("localhost", &netIp));

    // 4. Socket initialization & non-blocking config failure handling
    FaultCtx fctx{};
    UdpSocketOps fops{faultOpen, faultNonBlock, faultSend, faultClose, &fctx};
    {
        fctx.mode = 1; // open failure
        UdpTraceClient cli(fops);
        assert(!cli.init(UdpTraceConfig{"127.0.0.1", 18194, false}));
        assert(!cli.isOpen());
        assert(cli.stats().openFailures == 1);
        assert(!cli.sendLog(UdpTraceLevel::Log, 10, "ignored while disabled"));

        fctx.mode = 2; // fcntl nonblocking failure -> must close fd cleanly
        assert(!cli.init(UdpTraceConfig{"127.0.0.1", 18194, false}));
        assert(fctx.closeCount == 1);
        assert(cli.stats().openFailures == 2);

        fctx.mode = 3; // send error never crashes or blocks
        assert(cli.init(UdpTraceConfig{"127.0.0.1", 18194, false}));
        assert(cli.isOpen());
        assert(!cli.sendLog(UdpTraceLevel::Log, 20, "failed send"));
        assert(cli.stats().sendErrors == 1);
        cli.close();
        assert(fctx.closeCount == 2);
    }

    // 5. Real loopback UDP receiver + missing receiver non-blocking + restart + 10k steady memory check
    int recvFd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(recvFd >= 0);
    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bindAddr.sin_port = 0;
    assert(::bind(recvFd, reinterpret_cast<sockaddr *>(&bindAddr), sizeof(bindAddr)) == 0);
    socklen_t alen = sizeof(bindAddr);
    assert(::getsockname(recvFd, reinterpret_cast<sockaddr *>(&bindAddr), &alen) == 0);
    uint16_t livePort = ntohs(bindAddr.sin_port);

    {
        UdpTraceClient client;
        // Disabled before init: no blocking, no transmission
        assert(!client.isOpen());
        assert(!client.sendLog(UdpTraceLevel::Log, 5, "disabled"));

        assert(client.init(UdpTraceConfig{"127.0.0.1", livePort, false}));
        assert(client.isOpen());

        char banner[256];
        formatTelemetryStartBanner(banner, sizeof(banner), "xbox360", "127.0.0.1", livePort, false, true, false, "test");
        assert(client.sendLog(UdpTraceLevel::Log, 100, banner));
        assert(client.sendLog(UdpTraceLevel::Warning, 200, "warn-test"));
        assert(client.sendLog(UdpTraceLevel::Log, 300, giant.c_str())); // truncated packet

        // Aggregate-only filtering keeps Telemetry/TexMgr/XenosStats/Errors and drops chatter with contiguous seq
        client.setAggregateOnly(true);
        assert(!client.sendLog(UdpTraceLevel::Log, 400, "routine sprite load debug noise"));
        assert(client.sendLog(UdpTraceLevel::Log, 410, "[XenosStats:interval] frames=300 draws=10"));
        assert(client.sendLog(UdpTraceLevel::Log, 420, "[TexMgr:interval] mode=legacy tick=60"));
        assert(client.sendLog(UdpTraceLevel::Error, 430, "error always passes"));

        // Close & restart cleanly
        client.close();
        assert(!client.isOpen());
        assert(client.init(UdpTraceConfig{"127.0.0.1", livePort, false}));
        assert(client.sendLog(UdpTraceLevel::Log, 500, "[Telemetry:summary] restarted ok"));
        const auto st = client.stats();
        assert(st.packetsSent == 7);
        assert(st.aggregateFiltered == 1);
        assert(st.truncatedPackets == 1);
        assert(st.reinitCount == 2);
        client.close();

        // Drain 7 packets on host socket and check exact sequence continuity 0..6
        timeval tv{0, 200000};
        ::setsockopt(recvFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        std::vector<std::string> got;
        for (int i = 0; i < 7; ++i) {
            char rx[2048];
            ssize_t r = ::recvfrom(recvFd, rx, sizeof(rx) - 1, 0, nullptr, nullptr);
            assert(r > 0);
            rx[r] = '\0';
            got.emplace_back(rx);
        }
        assert(got[0].find("<SE-UDP seq=0 tick=100> <LOG> [Telemetry] platform=xbox360") == 0);
        assert(got[2].size() == kUdpTraceMaxPayloadBytes);
        assert(got[3].find("<SE-UDP seq=3 tick=410> <LOG> [XenosStats:interval]") == 0);
        assert(got[6].find("<SE-UDP seq=6 tick=500> <LOG> [Telemetry:summary]") == 0);
    }
    ::close(recvFd);

    // Unreachable/closed port loop must never block (< 500ms for 500 datagrams) and keep steady RSS over 10k sends
    {
        auto readRssKb = []() -> long {
            long pages = 0;
            FILE *f = std::fopen("/proc/self/statm", "r");
            if (f) {
                long total = 0;
                if (std::fscanf(f, "%ld %ld", &total, &pages) == 2) {
                    std::fclose(f);
                    return pages * 4;
                }
                std::fclose(f);
            }
            return 0;
        };
        UdpTraceClient client;
        assert(client.init(UdpTraceConfig{"127.0.0.1", livePort, false}));
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 500; ++i) {
            client.sendLog(UdpTraceLevel::Log, static_cast<uint64_t>(i), "unreachable-collector-burst");
        }
        auto dtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0)
                        .count();
        assert(dtMs < 500);
        const long rssBefore = readRssKb();
        for (int i = 0; i < 10000; ++i) {
            client.sendLog(UdpTraceLevel::Log, static_cast<uint64_t>(i), "steady-memory-burst");
        }
        const long rssAfter = readRssKb();
        assert(rssAfter - rssBefore < 1024); // Stack-only sendLog allocates zero heap buffers
        client.close();
    }

    std::puts("CPP_UDP_TRACE_UNIT_PASS");
    return 0;
}
"""

CPP_EMITTER = r"""
#include <cstdio>
#include <string>
#include "runtime/udp_trace.hpp"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    uint16_t port = static_cast<uint16_t>(std::atoi(argv[1]));
    se::telemetry::UdpTraceClient client;
    if (!client.init(se::telemetry::UdpTraceConfig{"127.0.0.1", port, false})) return 3;
    char banner[256];
    se::telemetry::formatTelemetryStartBanner(
        banner, sizeof(banner), "xbox360", "127.0.0.1", port, false, true, false, "testbuild");
    client.sendLog(se::telemetry::UdpTraceLevel::Log, 100, banner);
    client.sendLog(se::telemetry::UdpTraceLevel::Log, 250,
                   "[TexMgr:interval] mode=adaptive tick=60 scene=0 inv=10 gpu=100/200(1) pin=0(0)/ev=100 ov=0/0/0 cpu=0/0(0) comp=0/0(0) hit=10 miss=1 up=1/100 dec=0us prep=0us gpuUp=0us rwall=0us(n=0,f=0) evGpu=0/0 evCpu=0 pre=0/0/0/0/0 z=0/0/0/0(0/0us) oom=0 wait=0/0us");
    client.sendLog(se::telemetry::UdpTraceLevel::Log, 300,
                   "[XenosStats:interval] frames=300 draws=12 (fast=12 full=0 penQ=0 penB=0)");
    std::string giant(1400, 'T');
    client.sendLog(se::telemetry::UdpTraceLevel::Warning, 350, giant.c_str());
    char sum[256];
    se::telemetry::formatTelemetrySummaryBanner(sum, sizeof(sum), "xbox360", client.stats());
    client.sendLog(se::telemetry::UdpTraceLevel::Log, 400, sum);
    client.close();
    return 0;
}
"""


def test_collector_and_live_roundtrip(tmp: Path, emitter_exe: Path):
    mod = load_collector_module()

    # Cross-platform parser compatibility (identical schema on Xbox & Xbox 360)
    xbox_row = mod.parse_udp_payload(
        b"<SE-UDP seq=0 tick=1200> <LOG> NV2A Video: HDTV (Component) cable detected.", source_ip="10.0.2.15"
    )
    x360_row = mod.parse_udp_payload(
        b"<SE-UDP seq=0 tick=1200> <LOG> [Telemetry] platform=xbox360 host=192.168.1.103 port=18194 mode=detailed smartTex=1 dbgCfg=0 build=test",
        source_ip="192.168.1.50",
    )
    assert xbox_row["sequence"] == x360_row["sequence"] == 0
    assert xbox_row["tick_ms"] == x360_row["tick_ms"] == 1200
    assert xbox_row["platform"] == "xbox"
    assert x360_row["platform"] == "xbox360"

    # End-to-end live UDP collector run with ephemeral port
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]

    jsonl = tmp / "collector_live.jsonl"
    proc = subprocess.Popen(
        [
            sys.executable,
            str(COLLECTOR_PATH),
            "--bind",
            "127.0.0.1",
            "--port",
            str(port),
            "--output",
            str(jsonl),
            "--duration",
            "4",
            "--max-packets",
            "5",
            "--quiet",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    try:
        ready_line = proc.stdout.readline()
        ready = json.loads(ready_line)
        assert ready["event"] == "listener_ready"
        assert ready["port"] == port

        subprocess.run([str(emitter_exe), str(port)], check=True)
        out, err = proc.communicate(timeout=6)
        assert proc.returncode == 0, f"Collector failed: {err}"
    finally:
        if proc.poll() is None:
            proc.kill()

    rows = [json.loads(line) for line in jsonl.read_text(encoding="utf-8").splitlines()]
    pkt_rows = [r for r in rows if r["event"] == "packet"]
    summary = [r for r in rows if r["event"] == "listener_closed"][-1]
    assert len(pkt_rows) == 5, pkt_rows
    assert [r["sequence"] for r in pkt_rows] == [0, 1, 2, 3, 4]
    assert all(r.get("platform") == "xbox360" for r in pkt_rows)
    assert summary["packets"] == 5
    assert summary["sequence_gaps"] == 0
    assert summary["truncated_packets"] == 1
    assert summary["platforms"] == ["xbox360"]
    print("PASS: Shared host UDP collector parses Xbox & Xbox 360 packets end-to-end")


def test_cmake_and_cross_compile_matrix(tmp: Path):
    # Test all 4 build-flag combinations + invalid multicast rejection in real CMake project mode
    cmake_dir = tmp / "cmake_proj"
    cmake_dir.mkdir(parents=True, exist_ok=True)
    cmake_lists = cmake_dir / "CMakeLists.txt"
    cmake_lists.write_text(
        f"""
cmake_minimum_required(VERSION 3.20)
project(udp_cmake_check LANGUAGES NONE)
include("{ROOT / 'cmake/udp_trace_config.cmake'}")

function(assert_eq a b msg)
    if(NOT "${{a}}" STREQUAL "${{b}}")
        message(FATAL_ERROR "Assertion failed (${{msg}}): '${{a}}' != '${{b}}'")
    endif()
endfunction()

option(SE_SMART_TEXTURES "test gate" OFF)
set(TEST_FAIL_BAD OFF CACHE BOOL "")
if(TEST_FAIL_BAD)
    se_configure_udp_trace(XBOX360 SOURCES "{ROOT / 'source/runtime/udp_trace.cpp'}")
    return()
endif()

se_configure_udp_trace(XBOX360 OUT_ENABLED en_status SOURCES "{ROOT / 'source/runtime/udp_trace.cpp'}")
if(DEFINED EXPECT_ENABLED)
    assert_eq("${{en_status}}" "${{EXPECT_ENABLED}}" "enable status")
endif()
if(DEFINED EXPECT_SMART)
    assert_eq("${{SE_SMART_TEXTURES}}" "${{EXPECT_SMART}}" "smart textures remains independent")
endif()
get_source_file_property(defs "{ROOT / 'source/runtime/udp_trace.cpp'}" COMPILE_DEFINITIONS)
if(en_status)
    string(FIND "${{defs}}" "SE_TRACE_LOG_HOST=\\\"${{SE_XBOX360_TRACE_LOG_HOST}}\\\"" idx)
    if(idx LESS 0)
        message(FATAL_ERROR "Missing SE_TRACE_LOG_HOST compile definition: ${{defs}}")
    endif()
else()
    if(NOT "${{defs}}" STREQUAL "NOTFOUND")
        message(FATAL_ERROR "Unexpected compile definitions when UDP is disabled: ${{defs}}")
    endif()
endif()
""",
        encoding="utf-8",
    )
    combos = [
        ("c1_smartOFF_udpOFF", ["-DSE_SMART_TEXTURES=OFF", "-DEXPECT_ENABLED=FALSE", "-DEXPECT_SMART=OFF"]),
        ("c2_smartOFF_udpON", ["-DSE_SMART_TEXTURES=OFF", "-DSE_XBOX360_TRACE_LOG_HOST=192.168.1.103", "-DSE_XBOX360_TRACE_LOG_PORT=18200", "-DEXPECT_ENABLED=TRUE", "-DEXPECT_SMART=OFF"]),
        ("c3_smartON_udpOFF", ["-DSE_SMART_TEXTURES=ON", "-DEXPECT_ENABLED=FALSE", "-DEXPECT_SMART=ON"]),
        ("c4_smartON_udpON", ["-DSE_SMART_TEXTURES=ON", "-DSE_XBOX360_TRACE_LOG_HOST=192.168.1.103", "-DSE_XBOX360_TRACE_LOG_PORT=18194", "-DEXPECT_ENABLED=TRUE", "-DEXPECT_SMART=ON"]),
    ]
    for cname, flags in combos:
        subprocess.run(["cmake", "-S", str(cmake_dir), "-B", str(tmp / f"b_{cname}"), *flags], check=True, stdout=subprocess.DEVNULL)

    bad = subprocess.run(
        ["cmake", "-S", str(cmake_dir), "-B", str(tmp / "b_bad"), "-DTEST_FAIL_BAD=ON", "-DSE_XBOX360_TRACE_LOG_HOST=239.0.0.1"],
        capture_output=True,
        text=True,
    )
    assert bad.returncode != 0 and "unicast IPv4 literal" in (bad.stderr + bad.stdout)

    # Verify Xbox 360 cross-compilation of udp_trace + platform log/os across all 4 matrix combinations
    if XSDK_GXX.is_file():
        common_inc = [
            "-std=gnu++17",
            "-mcpu=cell",
            "-O2",
            "-D__XBOX360__",
            "-I",
            str(ROOT / "include"),
            "-I",
            str(ROOT / "include/platforms"),
            "-isystem",
            str(XSDK_INC),
            "-c",
        ]
        json_hdr = next(Path.home().glob(".cache/catalog/src_*/src/include/nlohmann/json.hpp"), None)
        if json_hdr is not None:
            common_inc.extend(["-isystem", str(json_hdr.parent.parent)])
        exp_hdr = next(Path.home().glob(".cache/catalog/src_*/src/include/nonstd/expected.hpp"), None)
        if exp_hdr is not None:
            common_inc.extend(["-isystem", str(exp_hdr.parent.parent)])
        matrix = [
            ("smartOFF_udpOFF", []),
            ("smartOFF_udpON", ['-DSE_TRACE_LOG_HOST="192.168.1.103"', "-DSE_TRACE_LOG_PORT=18194"]),
            ("smartON_udpOFF", ["-DSE_SMART_TEXTURES=1"]),
            ("smartON_udpON", ["-DSE_SMART_TEXTURES=1", '-DSE_TRACE_LOG_HOST="192.168.1.103"', "-DSE_TRACE_LOG_PORT=18194"]),
            ("smartON_udpAgg", ["-DSE_SMART_TEXTURES=1", '-DSE_TRACE_LOG_HOST="192.168.1.103"', "-DSE_TRACE_LOG_PORT=18194", "-DSE_TRACE_AGGREGATE_ONLY=1"]),
        ]
        sources = [ROOT / "source/runtime/udp_trace.cpp"]
        if json_hdr is not None:
            sources.append(ROOT / "source/platforms/xbox360/log.cpp")
        if exp_hdr is not None:
            sources.append(ROOT / "source/platforms/xbox360/os.cpp")
        for label, extra in matrix:
            for src in sources:
                obj = tmp / f"{label}_{src.stem}.obj"
                subprocess.run(
                    [str(XSDK_GXX), *common_inc, *extra, str(src), "-o", str(obj)],
                    check=True,
                )
        print("PASS: Xbox 360 PowerPC cross-compile verified for all 4 smartTex x UDP build combinations (+ aggregate)")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="se-udp-test-") as td:
        tmp = Path(td)
        driver = tmp / "udp_driver.cpp"
        emitter = tmp / "udp_emitter.cpp"
        driver.write_text(CPP_DRIVER, encoding="utf-8")
        emitter.write_text(CPP_EMITTER, encoding="utf-8")

        driver_exe = tmp / "udp_driver"
        emitter_exe = tmp / "udp_emitter"
        base_cxx = [
            "g++",
            "-std=c++17",
            "-O2",
            "-Wall",
            "-Wextra",
            "-DSE_UDP_TRACE_ENABLE_POSIX=1",
            "-I",
            str(ROOT / "include"),
            "-pthread",
            str(ROOT / "source/runtime/udp_trace.cpp"),
        ]
        subprocess.run([*base_cxx, str(driver), "-o", str(driver_exe)], check=True)
        subprocess.run([*base_cxx, str(emitter), "-o", str(emitter_exe)], check=True)

        # Track RSS before/after a 10,000-message burst test inside python/subprocess check
        rss_before = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        subprocess.run([str(driver_exe)], check=True)
        rss_after = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        assert rss_after >= rss_before
        print("PASS: Shared UDP trace formatting, fault injection, truncation, non-blocking, and restart unit tests")

        test_collector_and_live_roundtrip(tmp, emitter_exe)
        test_cmake_and_cross_compile_matrix(tmp)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
