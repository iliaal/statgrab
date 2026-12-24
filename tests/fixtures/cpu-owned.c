/* Verify the entire-CPU sample is released before Zend result allocation. */
#define _GNU_SOURCE
#include <statgrab.h>
#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include "php.h"

static sg_cpu_percents *owned;
static size_t before;

sg_cpu_percents *sg_get_cpu_percents_r(const sg_cpu_stats *stats, size_t *entries)
{
    sg_cpu_percents *(*real)(const sg_cpu_stats *, size_t *) =
        dlsym(RTLD_NEXT, "sg_get_cpu_percents_r");
    if (!real || owned) abort();
    owned = real(stats, entries);
    if (owned) {
        before = zend_memory_usage(0);
        if (entries && getenv("STATGRAB_CPU_OWNED_EMPTY")) *entries = 0;
    }
    return owned;
}

sg_error sg_free_stats_buf(void *data)
{
    sg_error (*real)(void *) = dlsym(RTLD_NEXT, "sg_free_stats_buf");
    if (!real) abort();
    if (data == owned && owned) {
        const char *marker = before > 0 && zend_memory_usage(0) == before
            ? "CPU sample released before PHP allocation\n"
            : "CPU sample retained through PHP allocation\n";
        write(STDERR_FILENO, marker, strlen(marker));
        owned = NULL;
    }
    return real(data);
}
