#include <stdint.h>

__attribute__((naked)) uintptr_t se_call_on_stack(uintptr_t (*fn)(void *), void *arg, void *top) {
    __asm volatile(
        "push {r4, lr}\n"
        "mov  r4, sp\n"
        "bic  r2, r2, #7\n"
        "mov  sp, r2\n"
        "mov  r2, r0\n"
        "mov  r0, r1\n"
        "blx  r2\n"
        "mov  sp, r4\n"
        "pop  {r4, pc}\n");
}
