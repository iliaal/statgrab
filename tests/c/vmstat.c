/* Replay the Linux paging reader and verify that unrelated rows bypass scanf. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <statgrab.h>

static char valid_vmstat[] =
    "nr_free_pages 123\n"
    "pgpgiX 999\n"
    "pgpgin\t888\n"
    "pgpgin not-a-counter\n"
    "pgpgin 4294967296\n"
    "pgpgouX 777\n"
    "pgpgout\t666\n"
    "pgpgout  8589934592\n"
    "pgpgout 555\n";
static char missing_vmstat[] = "pgpgin 1\npgpgout invalid\npgpgout2 2\n";
static char legacy_stat[] = "cpu 1 2 3 4\npage 44 55\n";
static char *vmstat;
static unsigned scanf_calls, stat_opens;
static int fixture_active;

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
    if (fixture_active && strcmp(path, "/proc/vmstat") == 0) {
        if (vmstat)
            return fmemopen(vmstat, strlen(vmstat), mode);
        errno = ENOENT;
        return NULL;
    }
    if (fixture_active && strcmp(path, "/proc/stat") == 0) {
        ++stat_opens;
        return fmemopen(legacy_stat, sizeof(legacy_stat) - 1, mode);
    }
    return __real_fopen(path, mode);
}

int VMSTAT_SCANF_WRAPPER(const char *input, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int parsed = vsscanf(input, format, args);
    va_end(args);
    if (fixture_active)
        ++scanf_calls;
    return parsed;
}

int main(int argc, char **argv)
{
    if (sg_init(1) != SG_ERROR_NONE) {
        fprintf(stderr, "FAIL: sg_init\n");
        return 1;
    }
    int route = argc != 2 || strcmp(argv[1], "--values-only") != 0;
    int failed = 0;
    fixture_active = 1;

    vmstat = valid_vmstat;
    size_t count = 0;
    const sg_page_stats *row = sg_get_page_stats(&count);
    if (!row || count != 1 || row->pages_pagein != 4294967296ULL ||
        row->pages_pageout != 8589934592ULL || stat_opens != 0) {
        fprintf(stderr, "FAIL: wrong vmstat counters or unexpected /proc/stat fallback\n");
        failed = 1;
    }
    if (route && scanf_calls != 3) {
        fprintf(stderr, "FAIL: expected three targeted scans, got %u\n", scanf_calls);
        failed = 1;
    }

    scanf_calls = 0;
    vmstat = missing_vmstat;
    row = sg_get_page_stats(&count);
    if (row || sg_get_error() != SG_ERROR_PARSE || stat_opens != 0) {
        fprintf(stderr, "FAIL: missing vmstat counter must report a parse error\n");
        failed = 1;
    }
    if (route && scanf_calls != 2) {
        fprintf(stderr, "FAIL: expected two scans for missing-counter fixture, got %u\n", scanf_calls);
        failed = 1;
    }

    vmstat = NULL;
    row = sg_get_page_stats(&count);
    if (!row || count != 1 || row->pages_pagein != 44 || row->pages_pageout != 55 || stat_opens != 1) {
        fprintf(stderr, "FAIL: legacy /proc/stat fallback counters differ\n");
        failed = 1;
    }

    fixture_active = 0;
    sg_shutdown();
    return failed;
}
