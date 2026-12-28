#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(TARGET_PLAYDATE) && TARGET_PLAYDATE
uintptr_t se_call_on_stack(uintptr_t (*fn)(void *), void *arg, void *top);
#else // simulator
static inline uintptr_t se_call_on_stack(uintptr_t (*fn)(void *), void *arg, void *top) {
    (void)top;
    return fn(arg);
}
#endif

#ifdef __cplusplus
}
#endif
