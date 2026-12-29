#include "se_exec_arena.h"
#include <stdlib.h>
#include <sys/mman.h>

#define SE_XBOX_JIT_SIZE SE_MB_MEM_SIZE(1u) /* 1 MB */

static se_exec_arena arena;
static int ready = 0;

static int ensure(void) {
    if (ready) return 1;
    void *memory = mmap(NULL, SE_XBOX_JIT_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (memory == MAP_FAILED) return 0;
    if (!se_exec_arena_init(&arena, memory, SE_XBOX_JIT_SIZE)) {
        munmap(memory,SE_XBOX_JIT_SIZE);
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
    (void)from;
    (void)to;
}

int se_sljit_exec_shutdown(void) {
    if (!ready) return 1;
    for(size_t i=0;i<arena.count;++i) if(arena.ranges[i].used) return 0;
    int ok = munmap(arena.base, SE_XBOX_JIT_SIZE) == 0;
    if (ok) { se_exec_arena_destroy(&arena); ready=0; arena.base=NULL; }
    return ok;
}
