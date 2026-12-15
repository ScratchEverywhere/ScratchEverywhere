#include "pd_api.h"
#include <errno.h>
#include <malloc.h>
#include <reent.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define SE_ARENA_MAX (14u * 1024 * 1024)
#define SE_ARENA_STEP (256u * 1024)
// for system
#define SE_ARENA_RESERVE (2u * 1024 * 1024)
#define SE_ARENA_MIN (1024u * 1024)

#define PAGE_SHIFT 14
#define PAGE_SIZE (1u << PAGE_SHIFT)
#define SMALL_MAX 512
#define GRAIN 16
#define NCLASSES (SMALL_MAX / GRAIN) // class c holds blocks of c * GRAIN bytes, c in 1..NCLASSES

static char *arena_base, *arena_end, *arena_brk;
static char *slab_low; // slab pages occupy [slab_low, arena_end); _sbrk may not pass it

static uint8_t page_class[(SE_ARENA_MAX >> PAGE_SHIFT) + 1]; // size class of each slab page
static void *free_list[NCLASSES + 1];
static char *carve_cur[NCLASSES + 1], *carve_end[NCLASSES + 1]; // unused rest of the class's newest page
static size_t small_live;                                       // bytes in live small blocks, counting the rounding

extern void *__real__malloc_r(struct _reent *, size_t);
extern void __real__free_r(struct _reent *, void *);
extern void *__real__realloc_r(struct _reent *, void *, size_t);

void se_heap_init(void *(*sysrealloc)(void *, size_t)) {
    size_t size = SE_ARENA_MAX;
    void *p = 0;
    for (; size >= SE_ARENA_MIN; size -= SE_ARENA_STEP) {
        p = sysrealloc(0, size);
        if (p) break;
    }
    if (!p) return;
    sysrealloc(p, 0);

    size = size > SE_ARENA_RESERVE + SE_ARENA_MIN ? size - SE_ARENA_RESERVE : size;
    p = sysrealloc(0, size);
    if (!p) return;

    arena_base = (char *)(((uintptr_t)p + 15) & ~(uintptr_t)15);
    arena_end = (char *)p + size;
    arena_brk = arena_base;
    slab_low = arena_base + (((size_t)(arena_end - arena_base) >> PAGE_SHIFT) << PAGE_SHIFT);
}

void *_sbrk(ptrdiff_t incr) {
    if (!arena_base || (incr > 0 && (size_t)incr > (size_t)(slab_low - arena_brk)) || (incr < 0 && (size_t)-incr > (size_t)(arena_brk - arena_base))) {
        errno = ENOMEM;
        return (void *)-1;
    }
    char *prev = arena_brk;
    arena_brk += incr;
    return prev;
}

static int is_small(const void *p) {
    return (const char *)p >= slab_low && (const char *)p < arena_end;
}

static unsigned class_of(const void *p) {
    return page_class[((const char *)p - arena_base) >> PAGE_SHIFT];
}

static void *small_alloc(size_t n) {
    unsigned c = n ? (unsigned)((n + GRAIN - 1) / GRAIN) : 1;
    void *p = free_list[c];
    if (p) {
        free_list[c] = *(void **)p;
        small_live += c * GRAIN;
        return p;
    }
    if ((size_t)(carve_end[c] - carve_cur[c]) < c * GRAIN) {
        if ((size_t)(slab_low - arena_brk) < PAGE_SIZE) return 0;
        slab_low -= PAGE_SIZE;
        page_class[(slab_low - arena_base) >> PAGE_SHIFT] = (uint8_t)c;
        carve_cur[c] = slab_low;
        carve_end[c] = slab_low + PAGE_SIZE;
    }
    p = carve_cur[c];
    carve_cur[c] += c * GRAIN;
    small_live += c * GRAIN;
    return p;
}

static void small_free(void *p) {
    const unsigned c = class_of(p);
    *(void **)p = free_list[c];
    free_list[c] = p;
    small_live -= c * GRAIN;
}

void *__wrap__malloc_r(struct _reent *r, size_t n) {
    if (n <= SMALL_MAX) {
        void *p = small_alloc(n);
        if (p) return p;
    }
    return __real__malloc_r(r, n);
}

void __wrap__free_r(struct _reent *r, void *p) {
    if (!p) return;
    if (is_small(p)) small_free(p);
    else __real__free_r(r, p);
}

void *__wrap__realloc_r(struct _reent *r, void *p, size_t n) {
    if (!p) return __wrap__malloc_r(r, n);
    if (n == 0) {
        __wrap__free_r(r, p);
        return 0;
    }
    if (!is_small(p)) return __real__realloc_r(r, p, n);

    const size_t capacity = class_of(p) * GRAIN;
    if (n <= capacity) return p;
    void *q = __wrap__malloc_r(r, n);
    if (!q) return 0;
    memcpy(q, p, capacity);
    small_free(p);
    return q;
}

void *__wrap__calloc_r(struct _reent *r, size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return 0;
    }
    const size_t total = count * size;
    void *p = __wrap__malloc_r(r, total);
    if (p) memset(p, 0, total);
    return p;
}

void *__wrap_malloc(size_t n) { return __wrap__malloc_r(_REENT, n); }
void __wrap_free(void *p) { __wrap__free_r(_REENT, p); }
void *__wrap_realloc(void *p, size_t n) { return __wrap__realloc_r(_REENT, p, n); }
void *__wrap_calloc(size_t count, size_t size) { return __wrap__calloc_r(_REENT, count, size); }

void se_heap_stats(size_t *arena, size_t *taken, size_t *small_in_use, size_t *largest_free) {
    *arena = (size_t)(arena_end - arena_base);
    *taken = (size_t)(arena_brk - arena_base) + (size_t)(arena_end - slab_low);
    *small_in_use = small_live;
    *largest_free = (size_t)(slab_low - arena_brk);
}
