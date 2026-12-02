#include <chrono>
#include <cstring>
#include <probe_core.hpp>
#include <sljitLir.h>
#include <thread>
#include <xodk.hpp>
extern "C" int se_sljit_exec_shutdown();
static unsigned alignment = ~0u;
// Entry ESP + 4 is the caller's stack alignment before CALL.
extern "C" __attribute__((naked)) unsigned stackAlignment() {
    __asm__ volatile("lea 4(%esp),%eax; and $15,%eax; ret");
}
static void report(const char *m, const char *d) { xodk::debug::screen::Print("FAIL %s %s\n", m, d ? d : ""); }
int main() {
    if (!xodk::graphics::video::SetMode(640, 480, 32, 0)) return 1;
    const auto check = [](const char *name, bool ok) {xodk::debug::screen::Print("%s: %s\n",name,ok?"PASS":"FAIL");return ok; };
    void *raw = se_sljit_malloc_exec(64);
    const unsigned char code[] = {0xb8, 42, 0, 0, 0, 0xc3};
    if (!raw) return 2;
    std::memcpy(raw, code, sizeof(code));
    bool ok = check("executable memory", reinterpret_cast<int (*)()>(raw)() == 42);
    check("shutdown rejects live code", se_sljit_exec_shutdown() == 0);
    se_sljit_free_exec(raw);
    ok &= check("integer / x87 / host callbacks", BytecodeJitInternal::probeBackend(report));
    auto *c = sljit_create_compiler(nullptr);
    sljit_emit_enter(c, 0, SLJIT_ARGS0(W), 1, 0, 0);
    auto *call = sljit_emit_call(c, SLJIT_CALL, SLJIT_ARGS0(W));
    sljit_set_target(call, reinterpret_cast<sljit_uw>(&stackAlignment));
    sljit_emit_return(c, SLJIT_MOV, SLJIT_R0, 0);
    void *machine = sljit_generate_code(c, 0, nullptr);
    sljit_free_compiler(c);
    if (!machine) return 3;
    alignment = reinterpret_cast<unsigned (*)()>(machine)();
    ok &= check("host callback stack aligned 16", alignment == 0);
    sljit_free_code(machine, nullptr);
    for (int i = 0; i < 100; ++i) {
        void *p = se_sljit_malloc_exec(128);
        if (!p) {
            ok = false;
            break;
        }
        se_sljit_free_exec(p);
    }
    ok &= check("arena cleanup", se_sljit_exec_shutdown() != 0);
    // A fresh mapping after teardown must also execute and free successfully.
    raw = se_sljit_malloc_exec(64);
    if (!raw) return 4;
    std::memcpy(raw, code, sizeof(code));
    ok &= check("reinitialize / execute", reinterpret_cast<int (*)()>(raw)() == 42);
    se_sljit_free_exec(raw);
    ok &= check("final cleanup", se_sljit_exec_shutdown() != 0);
    xodk::debug::screen::Print("SLJIT overall: %s\n", ok ? "PASS" : "FAIL");
    for (;;)
        std::this_thread::sleep_for(std::chrono::seconds(1));
}
