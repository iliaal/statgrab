/* Test-only Linux interposer: link speeds around ethtool's SPEED_UNKNOWN. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <statgrab.h>
#include <stddef.h>

/* Some PHP builds dlopen extensions with RTLD_DEEPBIND, which otherwise
 * bypasses preloaded stat suppliers. Disable it only in this test process. */
#ifdef RTLD_DEEPBIND
void *dlopen(const char *filename, int flags)
{
    void *(*next_dlopen)(const char *, int) = dlsym(RTLD_NEXT, "dlopen");
    return next_dlopen ? next_dlopen(filename, flags & ~RTLD_DEEPBIND) : NULL;
}
#endif

static const struct { char *name; unsigned long long speed, factor; } in[] = {
    {"unknown", 0xFFFFFFFFULL,  1000000},  /* SPEED_UNKNOWN */
    {"below",   0xFFFFFFFEULL,  1000000},
    {"above",   0x100000000ULL, 1000000},
    {"gigabit", 1000,           1000000},
    {"none",    0,              0},        /* no ethtool */
};
#define ROWS (sizeof(in) / sizeof(in[0]))

sg_network_iface_stats *sg_get_network_iface_stats(size_t *entries)
{
    static sg_network_iface_stats rows[ROWS];
    for (size_t i = 0; i < ROWS; i++) {
        rows[i].interface_name = in[i].name;
        rows[i].speed = in[i].speed;
        rows[i].factor = in[i].factor;
    }
    *entries = ROWS;
    return rows;
}
