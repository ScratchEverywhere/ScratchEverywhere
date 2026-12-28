#include "bytecode_jit.hpp"

#ifdef SE_JIT

#include <log.hpp>
#ifdef SE_SLJIT_SOFT_F64
#include "probe_soft.hpp"
#else
#include "probe_core.hpp"
#endif
#include <string>

namespace BytecodeJitInternal {

bool sljitProbe() {
    const auto report = [](const char *message, const char *detail) {
        Log::log(std::string("[jit] ") + message + (detail != nullptr ? std::string(": ") + detail : std::string()));
    };
#ifdef SE_SLJIT_SOFT_F64
    static const bool usable = [&] {
        const bool accurate = softProbe::run(report, true);
        BytecodeJitLir::SoftF64::setFastUsable(accurate && softProbe::run(report, false));
        return accurate;
    }();
#else
    static const bool usable = probeBackend(report);
#endif
#if defined(__XBOX__) || defined(__XBOX360__)
    static bool probeLogged = false;
    if (!probeLogged) {
        probeLogged = true;
        Log::log(std::string("[jit probe] SLJIT backend probe: ") + (usable ? "PASS" : "FAIL"));
    }
#endif
    return usable;
}

} // namespace BytecodeJitInternal

#endif
