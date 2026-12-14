// Replacement for the SDK's buildsupport/setup.c. Ours runs static constructors, zeroes .bss, and gives malloc a fast arena (see heap.c)
#include "pd_api.h"
#include <malloc.h>
#include <stddef.h>

typedef int(PDEventHandler)(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg);
extern PDEventHandler eventHandler;

extern PlaydateAPI *se_pd;

typedef void (*init_fn)(void);
extern init_fn __preinit_array_start[], __preinit_array_end[];
extern init_fn __init_array_start[], __init_array_end[];
extern init_fn __fini_array_start[], __fini_array_end[];

extern char __bss_start__[], __bss_end__[];

extern void se_heap_init(void *(*sysrealloc)(void *, size_t));

static void exec_array(init_fn *start, init_fn *end) {
    for (init_fn *f = start; f < end; ++f)
        (*f)();
}

int eventHandlerShim(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
    if (event == kEventInit) {
        for (volatile char *p = __bss_start__; p < __bss_end__; ++p)
            *p = 0;
        se_heap_init(playdate->system->realloc); // malloc is only valid from here on
        mallopt(M_TRIM_THRESHOLD, 0x7fffffff);
        mallopt(M_TOP_PAD, 1024 * 1024);
        se_pd = playdate;
        exec_array(__preinit_array_start, __preinit_array_end);
        exec_array(__init_array_start, __init_array_end);
    }
    int r = eventHandler(playdate, event, arg);
    if (event == kEventTerminate) exec_array(__fini_array_start, __fini_array_end);
    return r;
}

void *__dso_handle = 0;
void _init(void) {}
void _fini(void) {}
