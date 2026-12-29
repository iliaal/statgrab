/* Test-only Linux interposer: predictable rows without privileged devices. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <statgrab.h>
#include <stddef.h>
#include <stdlib.h>

/* Some PHP builds dlopen extensions with RTLD_DEEPBIND, which otherwise
 * bypasses preloaded stat suppliers. Disable it only in this test process. */
#ifdef RTLD_DEEPBIND
void *dlopen(const char *filename, int flags)
{
    void *(*next_dlopen)(const char *, int) = dlsym(RTLD_NEXT, "dlopen");
    return next_dlopen ? next_dlopen(filename, flags & ~RTLD_DEEPBIND) : NULL;
}
#endif

static char *names[] = {
    "0", "0", NULL, "2", "02", "02", "-1", "-1",
    "11", "9223372036854775807", "sda", "sda", NULL, "", "",
    "-9223372036854775808", "-9223372036854775808",
    "-9223372036854775809", "9223372036854775808", "9223372036854775808",
    "+1", "-0", "00", "1 ", " 1", "0001"
};
#define ROWS (sizeof(names) / sizeof(names[0]))

sg_disk_io_stats *sg_get_disk_io_stats(size_t *entries)
{
    static sg_disk_io_stats rows[ROWS];
    for (size_t i = 0; i < ROWS; i++) {
        rows[i].disk_name = names[i];
        rows[i].read_bytes = i;
        rows[i].write_bytes = 100 + i;
        rows[i].systime = 200 + i;
    }
    *entries = ROWS;
    return rows;
}

sg_disk_io_stats *sg_get_disk_io_stats_diff(size_t *entries)
{
    return sg_get_disk_io_stats(entries);
}

sg_network_io_stats *sg_get_network_io_stats(size_t *entries)
{
    static sg_network_io_stats rows[ROWS];
    for (size_t i = 0; i < ROWS; i++) {
        rows[i].interface_name = names[i];
        rows[i].tx = i;
        rows[i].rx = 100 + i;
        rows[i].ipackets = 200 + i;
        rows[i].opackets = 300 + i;
        rows[i].ierrors = 400 + i;
        rows[i].oerrors = 500 + i;
        rows[i].collisions = 600 + i;
        rows[i].systime = 700 + i;
    }
    *entries = ROWS;
    return rows;
}

sg_network_io_stats *sg_get_network_io_stats_diff(size_t *entries)
{
    return sg_get_network_io_stats(entries);
}

sg_network_iface_stats *sg_get_network_iface_stats(size_t *entries)
{
    static sg_network_iface_stats rows[ROWS];
    for (size_t i = 0; i < ROWS; i++) {
        rows[i].interface_name = names[i];
        rows[i].speed = i;
        rows[i].factor = 1000000 + i;
        rows[i].duplex = (sg_iface_duplex)(i % 3);
        rows[i].up = i % 2 == 0 ? SG_IFACE_UP : SG_IFACE_DOWN;
        rows[i].systime = 1700 + i;
    }
    *entries = ROWS;
    return rows;
}

sg_fs_stats *sg_get_fs_stats(size_t *entries)
{
    static sg_fs_stats rows[ROWS];
    if (getenv("STATGRAB_EMPTY_FS_ROWS")) {
        *entries = 0;
        return rows;
    }
    for (size_t i = 0; i < ROWS; i++) {
        rows[i].device_name = i == 0 ? NULL : "/dev/sda";
        rows[i].device_canonical = i == 1 ? NULL : "/dev/disk/by-id/demo";
        rows[i].fs_type = i == 2 ? NULL : "ext4";
        rows[i].mnt_point = i == 3 ? NULL : "/mnt/demo";
        rows[i].device_type = sg_fs_regular;
        rows[i].size = 100 + i;
        rows[i].used = 200 + i;
        rows[i].free = 300 + i;
        rows[i].avail = 400 + i;
        rows[i].total_inodes = 500 + i;
        rows[i].used_inodes = 600 + i;
        rows[i].free_inodes = 700 + i;
        rows[i].avail_inodes = 800 + i;
        rows[i].io_size = 900 + i;
        rows[i].block_size = 1000 + i;
        rows[i].total_blocks = 1100 + i;
        rows[i].free_blocks = 1200 + i;
        rows[i].used_blocks = 1300 + i;
        rows[i].avail_blocks = 1400 + i;
        rows[i].systime = 1500 + i;
    }
    *entries = ROWS;
    return rows;
}
