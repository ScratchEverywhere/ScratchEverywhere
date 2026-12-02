#include <chrono>
#include <thread>
#include <xodk.hpp>
int main() {
    if (!xodk::graphics::video::SetMode(640, 480, 32, 0)) return 1;
    std::byte bytes[32];
    auto r = xodk::network::tls::GenerateRandom(bytes);
    xodk::debug::screen::Print("Official v0.1.3 RNG: %s\n", xodk::network::tls::DescribeResult(r));
    auto info = xodk::network::tls::GetRandomInfo();
    xodk::debug::screen::Print("seeded=%u read=%u written=%u\n", info.seeded, info.seedFileRead, info.seedFileWritten);
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
