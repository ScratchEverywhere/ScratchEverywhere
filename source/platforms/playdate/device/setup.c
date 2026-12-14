// Replacement for the SDK's buildsupport/setup.c. Ours runs static constructors, zeroes .bss, and routes malloc properly
#include "pd_api.h"
#include <stddef.h>

typedef int(PDEventHandler)(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg);
extern PDEventHandler eventHandler;

extern PlaydateAPI *se_pd;

typedef void (*init_fn)(void);
extern init_fn __preinit_array_start[], __preinit_array_end[];
extern init_fn __init_array_start[], __init_array_end[];
extern init_fn __fini_array_start[], __fini_array_end[];

extern char __bss_start__[], __bss_end__[];

static void *(*pdrealloc)(void *ptr, size_t size);

static void exec_array(init_fn *start, init_fn *end) {
    for (init_fn *f = start; f < end; ++f)
        (*f)();
}

int eventHandlerShim(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
    if (event == kEventInit) {
        for (volatile char *p = __bss_start__; p < __bss_end__; ++p)
            *p = 0;
        pdrealloc = playdate->system->realloc; // malloc is only valid from here on
        se_pd = playdate;
        exec_array(__preinit_array_start, __preinit_array_end);
        exec_array(__init_array_start, __init_array_end);
    }
    int r = eventHandler(playdate, event, arg);
    if (event == kEventTerminate) exec_array(__fini_array_start, __fini_array_end);
    return r;
}

struct _reent;
void *_malloc_r(struct _reent *r, size_t n) {
    (void)r;
    return pdrealloc(NULL, n);
}
void *_realloc_r(struct _reent *r, void *p, size_t n) {
    (void)r;
    return pdrealloc(p, n);
}
void _free_r(struct _reent *r, void *p) {
    (void)r;
    if (p) pdrealloc(p, 0);
}
void *_calloc_r(struct _reent *r, size_t n, size_t s) {
    (void)r;
    size_t total = n * s;
    void *p = pdrealloc(NULL, total);
    if (p) {
        unsigned char *b = (unsigned char *)p;
        for (size_t i = 0; i < total; ++i)
            b[i] = 0;
    }
    return p;
}

void *__dso_handle = 0;
void _init(void) {}
void _fini(void) {}
