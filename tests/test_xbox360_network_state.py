#!/usr/bin/env python3
"""Run the Xbox 360 OS network functions with controllable XSDK link/DHCP state."""
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / "source/platforms/xbox360/os.cpp").read_text()
network = source[source.index("bool isOnline() {"):source.index("std::string getUsername()")]
driver = r'''
#include <cassert>
#include <cerrno>
#include <cstdint>
#include <string>
#include <netinet/in.h>
constexpr uint32_t XSDK_NET_LINK_ACTIVE = 1;
static uint32_t link = XSDK_NET_LINK_ACTIVE;
static int linkError = 0, addressError = 0, pending = 0, sleeps = 0;
int xsdk_net_link(uint32_t *out) { *out = link; return linkError; }
int xsdk_net_address(in_addr *out) {
    if (pending > 0) { --pending; return EAGAIN; }
    out->s_addr = addressError ? 0 : 1;
    return addressError;
}
void xsdk_thread_sleep(int) { ++sleeps; }
namespace Log {
void log(const std::string &) {}
void logWarning(const std::string &) {}
void initNetworkTrace() {}
}
namespace OS {
// Kept for reproducing the old implementation, which consulted this stale flag.
[[maybe_unused]] static bool netReady = false;
'''
main = r'''
}
int main() {
    // Production boot has no UDP trace to initialize a private flag.
    assert(OS::isOnline());
    assert(sleeps == 0);
    assert(OS::initWifi());
    OS::deInitWifi(); // Last HTTP/socket user releases its reference.
    assert(OS::isOnline());
    OS::deInitWifi();
    assert(OS::isOnline());
    link = 0;
    assert(!OS::isOnline());
    assert(!OS::initWifi());
    link = XSDK_NET_LINK_ACTIVE;
    addressError = EAGAIN;
    assert(!OS::isOnline());
    assert(!OS::initWifi());
    assert(sleeps == 30); // Bounded DHCP wait.
    addressError = EADDRNOTAVAIL;
    assert(!OS::isOnline());
    addressError = 0;
    pending = 3;
    assert(OS::initWifi());
    assert(OS::isOnline());
    assert(sleeps == 32); // isOnline consumed one pending probe without sleeping.
    linkError = ENETDOWN;
    assert(!OS::isOnline());
    linkError = 0;
    assert(OS::isOnline()); // Recovery requires no private state transition.
}
'''
with tempfile.TemporaryDirectory(prefix="xbox360-network-") as temp:
    cpp = pathlib.Path(temp) / "network.cpp"
    cpp.write_text(driver + network + main)
    binary = pathlib.Path(temp) / "network"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True)
print("PASS: production boot, last socket cleanup, DHCP, unplug and recovery")
