/* Allocation faults while collecting and publishing filesystem rows. */
#define _GNU_SOURCE
#include <errno.h>
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>
#include <statgrab.h>

/* Negative faults target the output vector (-1) or the first five
 * mount string allocations (-2..-6, including symlink resolution).
 * Positive faults target copies into the output vector, after endmntent. */
static int fault, armed, hit, step, opened, closed;
static FILE *fixture;
static void *live[512];
static char link_name[256];

void *__real_realloc(void *, size_t);
void __real_free(void *);
int __real_endmntent(FILE *);

static int index_of(void *p)
{
    if (p)
        for (int i = 0; i < 512; ++i)
            if (live[i] == p)
                return i;
    return -1;
}

void *__wrap_realloc(void *p, size_t size)
{
    int index = index_of(p);
    if (armed && !hit && ((fault == -1 && closed && size > 1024) ||
        (fault > 0 && closed && size < 128 && ++step == fault) ||
        (fault < -1 && fixture && size < 128 && ++step == -fault - 1))) {
        ++hit;
        errno = ENOMEM;
        return NULL;
    }
    void *result = __real_realloc(p, size);
    if (result && index >= 0)
        live[index] = result;
    else if (result && armed && opened) {
        for (int i = 0; i < 512; ++i)
            if (!live[i]) {
                live[i] = result;
                return result;
            }
        abort();
    }
    return result;
}

void __wrap_free(void *p)
{
    int index = index_of(p);
    if (index >= 0)
        live[index] = NULL;
    __real_free(p);
}

FILE *__wrap_setmntent(const char *path, const char *mode)
{
    (void)path;
    (void)mode;
    if (fixture)
        abort();
    fixture = tmpfile();
    if (!fixture)
        abort();
    ++opened;
    fprintf(fixture, "%s / samplefs rw 0 0\n", link_name);
    fputs("ignored / otherfs rw 0 0\nfailed /gone samplefs rw 0 0\n", fixture);
    for (int i = 1; i < 17; ++i)
        fprintf(fixture, "disk%02d / samplefs rw 0 0\n", i);
    rewind(fixture);
    return fixture;
}

int __wrap_endmntent(FILE *f)
{
    if (f != fixture)
        abort();
    fixture = NULL;
    ++closed;
    return __real_endmntent(f);
}

#define FIXED_STATVFS(type) \
    if (!strcmp(path, "/gone")) { errno = ENOENT; return -1; } \
    memset(out, 0, sizeof(type)); \
    out->f_bsize = out->f_frsize = 4096; \
    out->f_blocks = 100; out->f_bfree = 40; out->f_bavail = 30; \
    out->f_files = 200; out->f_ffree = 80; out->f_favail = 70; \
    return 0
int __wrap_statvfs(const char *path, struct statvfs *out)
{
    FIXED_STATVFS(struct statvfs);
}
int __wrap_statvfs64(const char *path, struct statvfs64 *out)
{
    FIXED_STATVFS(struct statvfs64);
}

time_t __wrap_time(time_t *out)
{
    if (out)
        *out = 1700000000;
    return 1700000000;
}

static int check_rows(const sg_fs_stats *rows, size_t count, int diff)
{
    if (!rows || count != 17)
        return 0;
    for (size_t i = 0; i < count; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "disk%02zu", i);
        const sg_fs_stats *r = &rows[i];
        if (!r->device_name || !r->device_canonical || !r->fs_type || !r->mnt_point ||
            strcmp(r->device_name, i ? name : link_name) ||
            strcmp(r->device_canonical, i ? name : "/") ||
            strcmp(r->fs_type, "samplefs") || strcmp(r->mnt_point, "/") ||
            r->device_type != sg_fs_unknown || r->size != (diff ? 0 : 409600) ||
            r->used != (diff ? 0 : 245760) || r->free != 163840 ||
            r->avail != (diff ? 0 : 122880) || r->total_inodes != (diff ? 0 : 200) ||
            r->used_inodes != (diff ? 0 : 120) || r->free_inodes != (diff ? 0 : 80) ||
            r->avail_inodes != (diff ? 0 : 70) || r->io_size != (diff ? 0 : 4096) ||
            r->block_size != (diff ? 0 : 4096) || r->total_blocks != (diff ? 0 : 100) ||
            r->used_blocks != (diff ? 0 : 60) || r->free_blocks != (diff ? 0 : 40) ||
            r->avail_blocks != (diff ? 0 : 30) || r->systime != 1700000000)
            return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3)
        return 2;
    fault = atoi(argv[1]);
    int owned = atoi(argv[2]);
    char dir[] = "/tmp/sg-fs-result-XXXXXX";
    if (!mkdtemp(dir))
        return 2;
    snprintf(link_name, sizeof(link_name), "%s/disk", dir);
    if (symlink("/", link_name) || sg_init(1) != SG_ERROR_NONE)
        return 2;
    const char *selected[] = {"samplefs", NULL};
    if (sg_set_valid_filesystems(selected) != SG_ERROR_NONE)
        return 2;
    size_t entries = 99;
    if (owned == 2) {
        sg_fs_stats *baseline = sg_get_fs_stats(&entries);
        if (!check_rows(baseline, entries, 0))
            return 2;
        opened = closed = 0;
        entries = 99;
    }
    armed = 1;
    sg_fs_stats *rows = owned == 2 ? sg_get_fs_stats_diff(&entries) :
        owned ? sg_get_fs_stats_r(&entries) : sg_get_fs_stats(&entries);
    sg_error error = sg_get_error();
    int saved = sg_get_error_errno();
    armed = 0;
    int ok = fault ? (hit == 1 && !rows && !entries && error == SG_ERROR_MALLOC && saved == ENOMEM)
                   : (check_rows(rows, entries, owned == 2) && error == SG_ERROR_NONE);
    ok &= opened == 1 && closed == 1 && !fixture;
    if (fixture) {
        __real_endmntent(fixture);
        fixture = NULL;
    }
    if (owned == 1 && rows)
        sg_free_stats_buf(rows);
    /* Every failed sample must release temporary allocations and recover. */
    entries = 99;
    rows = owned == 2 ? sg_get_fs_stats_diff(&entries) :
        owned ? sg_get_fs_stats_r(&entries) : sg_get_fs_stats(&entries);
    ok &= check_rows(rows, entries, owned == 2 && !fault) && sg_get_error() == SG_ERROR_NONE;
    if (owned == 1 && rows)
        sg_free_stats_buf(rows);
    if (!fault && owned == 2) {
        sg_fs_stats *last = sg_get_fs_stats_r(&entries);
        ok &= check_rows(last, entries, 0);
        sg_fs_stats *now = sg_get_fs_stats_r(&entries);
        ok &= check_rows(now, entries, 0);
        sg_fs_stats *between = last && now ? sg_get_fs_stats_diff_between(now, last, &entries) : NULL;
        ok &= check_rows(between, entries, 1);
        sg_free_stats_buf(last);
        sg_free_stats_buf(now);
        sg_free_stats_buf(between);
    }
    sg_shutdown();
    int leaks = 0;
    for (int i = 0; i < 512; ++i)
        leaks += live[i] != NULL;
    unlink(link_name);
    rmdir(dir);
    ok &= leaks == 0;
    printf("%s fault=%d owned=%d error=%d errno=%d hit=%d opened=%d closed=%d live=%d\n",
        ok ? "PASS" : "FAIL", fault, owned, error, saved, hit, opened, closed, leaks);
    return !ok;
}
