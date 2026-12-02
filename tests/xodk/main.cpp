#include <xodk.hpp>
#include <chrono>
#include <expected>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <thread>

extern "C" unsigned se_c17_probe();
static_assert(sizeof(void *) == 4);
// Match the existing application's stack reserve, independently of exception use.
extern "C" const unsigned long xodk_main_thread_stack_size = 512 * 1024;

int main() {
    if (!xodk::graphics::video::SetMode(640, 480, 32, 0)) return 1;
    std::mutex mutex;
    std::expected<unsigned, int> value(se_c17_probe());
    {
        std::lock_guard lock(mutex);
        if (!value || *value != 17) return 2;
    }
    try {
        throw std::runtime_error("toolchain probe");
    } catch (const std::runtime_error &) {
        xodk::debug::screen::Print("C17 / C++23 / exceptions: PASS\n");
    }
    std::error_code error;
    const bool disc = std::filesystem::exists("D:\\default.xbe", error);
    xodk::debug::screen::Print(disc && !error ? "filesystem: PASS\n" : "filesystem: FAIL\n");
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
}
