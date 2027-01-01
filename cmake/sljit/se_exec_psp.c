#include "se_exec_arena.h"
#include <malloc.h>
#include <psputils.h>
#include <stdlib.h>

#define SE_PSP_JIT_SIZE (2u << 20)

static se_exec_arena arena;
static int ready = 0;

static int ensure(void) {
    if (ready) return 1;
    void *memory = memalign(64, SE_PSP_JIT_SIZE);
    if (memory == NULL) {
        se_exec_fail("not enough memory for the JIT code buffer");
        return 0;
    }
    if (!se_exec_arena_init(&arena, memory, SE_PSP_JIT_SIZE)) {
        free(memory);
        return 0;
    }
    ready = 1;
    return 1;
}

void *se_sljit_malloc_exec(unsigned long size) {
    if (!ensure()) return NULL;
    return se_exec_arena_alloc(&arena, size);
}

void se_sljit_free_exec(void *ptr) {
    if (!ready || ptr == NULL) return;
    se_exec_arena_free(&arena, (size_t)((uint8_t *)ptr - arena.base));
}

long se_sljit_exec_offset(void *ptr) {
    (void)ptr;
    return 0;
}

void se_sljit_update_wx(void *from, void *to, int executable) {
    (void)from;
    (void)to;
    (void)executable;
}

void se_sljit_cache_flush(void *from, void *to) {
    const unsigned int size = (unsigned int)((uint8_t *)to - (uint8_t *)from);
    sceKernelDcacheWritebackInvalidateRange(from, size);
    sceKernelIcacheInvalidateRange(from, size);
}
