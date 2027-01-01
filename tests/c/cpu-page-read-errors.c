/* Reject failed Linux proc reads without replacing the last good sample. */
#define _GNU_SOURCE
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

#ifndef IO_FOPEN
#define IO_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

enum { CPU, PAGE, LEGACY };
static int armed, kind, fault, opened, closed, faults;
static const char *input;
static size_t offset, length;
FILE *REAL(IO_FOPEN)(const char *, const char *);

static ssize_t read_fixture(void *cookie, char *buffer, size_t size)
{
    (void)cookie;
    if (offset == length && fault) {
        ++faults;
        errno = EIO;
        return -1;
    }
    if (size > length - offset)
        size = length - offset;
    memcpy(buffer, input + offset, size);
    offset += size;
    return (ssize_t)size;
}

static int close_fixture(void *cookie)
{
    (void)cookie;
    ++closed;
    errno = EINVAL;
    return 0;
}

FILE *WRAP(IO_FOPEN)(const char *path, const char *mode)
{
    if (armed && kind == LEGACY && !strcmp(path, "/proc/vmstat")) {
        errno = ENOENT;
        return NULL;
    }
    if (!armed || strcmp(path, kind == PAGE ? "/proc/vmstat" : "/proc/stat"))
        return REAL(IO_FOPEN)(path, mode);
    offset = 0;
    length = strlen(input);
    cookie_io_functions_t io = { .read = read_fixture, .close = close_fixture };
    FILE *f = fopencookie(NULL, mode, io);
    if (!f) abort();
    ++opened;
    return f;
}

static void fixture(const char *data, int fail)
{
    input = data;
    fault = fail;
    opened = closed = faults = 0;
}

static void *collect(int api, size_t *count)
{
    if (kind == CPU) {
        if (api == 0) return sg_get_cpu_stats(count);
        if (api == 1) return sg_get_cpu_stats_r(count);
        return sg_get_cpu_stats_diff(count);
    }
    if (api == 0) return sg_get_page_stats(count);
    if (api == 1) return sg_get_page_stats_r(count);
    return sg_get_page_stats_diff(count);
}

static int values(const void *sample, size_t count, unsigned long long unit)
{
    if (!sample || count != 1) return 0;
    if (kind == CPU) {
        const sg_cpu_stats *row = sample;
        return row->user == unit && row->nice == unit * 2 &&
            row->kernel == unit * 3 && row->idle == unit * 4 &&
            row->iowait == unit * 5 && row->total == unit * 10 &&
            row->interrupts == unit * 6 && row->context_switches == unit * 7 &&
            row->soft_interrupts == unit * 8;
    }
    const sg_page_stats *row = sample;
    return row->pages_pagein == unit && row->pages_pageout == unit * 2;
}

static const char *good(int next)
{
    if (kind == CPU)
        return next ? "cpu 150 300 450 600 750\nintr 900\nctxt 1050\nsoftirq 1200\n" :
            "cpu 100 200 300 400 500\nintr 600\nctxt 700\nsoftirq 800\n";
    if (kind == PAGE)
        return next ? "pgpgin 150\npgpgout 300\n" : "pgpgin 100\npgpgout 200\n";
    return next ? "cpu 1 2 3 4\npage 150 300\n" : "cpu 1 2 3 4\npage 100 200\n";
}

int main(int argc, char **argv)
{
    if (argc != 5 || !setlocale(LC_ALL, "")) return 2;
    kind = atoi(argv[1]);
    int api = atoi(argv[2]), cut = atoi(argv[3]), seeded = atoi(argv[4]);
    if (sg_init(1) != SG_ERROR_NONE) return 2;
    armed = 1;
    size_t count = 0;
    int failed = 0;

    void *row = NULL;
    if (seeded) {
        fixture(good(0), 0);
        row = collect(0, &count);
        if (!values(row, count, 100) || opened != 1 || closed != 1) return 2;
    }

    /* A clean EOF without aggregate ticks is not a valid CPU sample, even
       if ancillary counters (or duplicate rows) were parsed. */
    if (kind == CPU) {
        const char *no_cpu[] = {"intr 720\n", "ctxt 840\n", "softirq 960\n",
            "intr 1\nintr 2\nintr 3\nintr 4\ncpu0 120 240 360 480 600\n"};
        fixture(no_cpu[cut], 0);
        count = 99;
        void *incomplete = collect(api, &count);
        if (incomplete || count != 0 || sg_get_error() != SG_ERROR_PARSE ||
            opened != 1 || closed != 1 || faults != 0 || offset != length ||
            (seeded && !values(row, 1, 100))) {
            fprintf(stderr, "FAIL: missing aggregate cpu row accepted (api=%d cut=%d seeded=%d)\n",
                api, cut, seeded);
            failed = 1;
        }
        if (incomplete && api == 1) sg_free_stats_buf(incomplete);
    }

    /* Repeated paging counters are not two distinct fields. A clean EOF
       or a read error after those rows must leave the previous sample intact. */
    if (kind == PAGE) {
        const char *duplicate_only[] = {
            "pgpgin 120\npgpgin 140\n",
            "pgpgout 240\npgpgout 280\n",
            "pgpgin 120\npgpgout invalid\npgpgin 140\n",
            "pgpgout 240\npgpgin invalid\npgpgout 280\n"
        };
        for (int read_fault = 0; read_fault <= 1; ++read_fault) {
            fixture(duplicate_only[cut], read_fault);
            count = 99;
            void *incomplete = collect(api, &count);
            sg_error_details error = {0};
            sg_get_error_details(&error);
            if (incomplete || count != 0 || error.error != SG_ERROR_PARSE ||
                (read_fault && error.errno_value != EIO) ||
                opened != 1 || closed != 1 || faults != read_fault || offset != length ||
                (seeded && !values(row, 1, 100))) {
                fprintf(stderr, "FAIL: duplicate-only paging sample (api=%d cut=%d seeded=%d read_fault=%d)\n",
                    api, cut, seeded, read_fault);
                failed = 1;
            }
            if (incomplete && api == 1) sg_free_stats_buf(incomplete);
        }
    }

    /* Full lines, partial final lines, and read failures before any data. */
    const char *cpu[] = {"", "cpu 120 240 360 480 600\n", "cpu 120 240",
        "cpu 120 240 360 480 600\nintr 720\nctxt 840\nsoftirq 960"};
    const char *page[] = {"", "pgpgin 120\n", "pgpgin 120\npgpgout ",
        "pgpgin 120\npgpgout 240"};
    const char *legacy[] = {"", "cpu 1 2 3 4\n", "cpu 1 2 3 4\npage 120",
        "cpu 1 2 3 4\npage 120 240"};
    fixture((kind == CPU ? cpu : kind == PAGE ? page : legacy)[cut], 1);
    count = 99;
    void *bad = collect(api, &count);
    sg_error_details error = {0};
    sg_get_error_details(&error);
    if (bad || count != 0 || error.error != SG_ERROR_PARSE ||
        error.errno_value != EIO || !error.error_arg ||
        strcmp(error.error_arg, kind == PAGE ? "/proc/vmstat" : "/proc/stat") ||
        opened != 1 || closed != 1 || faults != 1) {
        fprintf(stderr, "FAIL kind=%d api=%d cut=%d: sample=%p count=%zu error=%d errno=%d opened=%d closed=%d faults=%d\n",
            kind, api, cut, bad, count, error.error, error.errno_value, opened, closed, faults);
        failed = 1;
    }
    if (bad && api == 1) sg_free_stats_buf(bad);
    if (seeded && !values(row, 1, 100)) {
        fprintf(stderr, "FAIL: failed refresh overwrote last good sample\n");
        failed = 1;
    }

    if (kind == CPU && api == 2 && seeded) {
        /* A failed first diff must not look like a cached valid diff. */
        fixture(cpu[cut], 1);
        count = 99;
        if (sg_get_cpu_percents_of(sg_last_diff_cpu_percent, &count) != NULL ||
            count != 0 || faults != 1 || closed != 1) {
            fprintf(stderr, "FAIL: failed first diff exposed a cached CPU percentage\n");
            failed = 1;
        }
    }

    /* Recovery must compare to the previous valid sample, not partial data. */
    fixture(good(1), 0);
    row = collect(2, &count);
    if (!values(row, count, seeded ? 50 : 150) || opened != 1 || closed != 1) {
        fprintf(stderr, "FAIL: recovery delta used incomplete sample\n");
        failed = 1;
    }
    if (kind == CPU && seeded) {
        const sg_cpu_percents *percent = sg_get_cpu_percents_of(sg_last_diff_cpu_percent, &count);
        if (!percent || count != 1) return 2;
        double user = percent->user;
        fixture(cpu[cut], 1);
        if (collect(2, &count) != NULL) failed = 1;
        fixture(cpu[cut], 1);
        percent = sg_get_cpu_percents_of(sg_last_diff_cpu_percent, &count);
        if (!percent || count != 1 || percent->user != user || opened != 0) {
            fprintf(stderr, "FAIL: failed refresh discarded a valid cached diff\n");
            failed = 1;
        }
    }
    /* A reader that has all required newline-terminated rows need not read EOF. */
    fixture(good(1), 1);
    row = collect(0, &count);
    if (!values(row, count, 150) || faults != 0 || closed != 1) {
        fprintf(stderr, "FAIL: completed scan did not stop before unread error\n");
        failed = 1;
    }
    /* Preserve all valid counters with a clean EOF and no final newline. */
    char complete[128];
    snprintf(complete, sizeof(complete), "%s", good(1));
    complete[strlen(complete) - 1] = '\0';
    fixture(complete, 0);
    row = collect(0, &count);
    if (!values(row, count, 150) || faults != 0 || closed != 1) {
        fprintf(stderr, "FAIL: clean EOF without final newline changed\n");
        failed = 1;
    }
    if (kind == PAGE) {
        /* Before both distinct counters are present, a successfully converted
           duplicate keeps the latest value. After both, stop as before. */
        const char *complete_rows[] = {
            "pgpgin 120\npgpgin 150\npgpgout 300\n",
            "pgpgout 240\npgpgout 300\npgpgin 150\n",
            "pgpgin 150\npgpgin invalid\npgpgout 300\n",
            "pgpgout 300\npgpgout invalid\npgpgin 150\n",
            "pgpgin 150\npgpgout 300\npgpgin 999\n",
            "pgpgout 300\npgpgin 150\npgpgout 999\n"
        };
        for (size_t i = 0; i < sizeof(complete_rows) / sizeof(complete_rows[0]); ++i) {
            fixture(good(0), 0);
            row = collect(0, &count);
            if (!values(row, count, 100)) return 2;
            fixture(complete_rows[i], 1);
            void *complete_row = collect(api, &count);
            if (!values(complete_row, count, api == 2 ? 50 : 150) ||
                opened != 1 || closed != 1 || faults != 0) {
                fprintf(stderr, "FAIL: complete duplicate paging rows (api=%d fixture=%zu)\n", api, i);
                failed = 1;
            }
            if (complete_row && api == 1) sg_free_stats_buf(complete_row);
        }
    }
    if (kind == LEGACY) {
        /* A clean EOF with no page row cannot be a successful zero sample. */
        fixture("cpu 1 2 3 4\n", 0);
        count = 99;
        bad = collect(0, &count);
        if (bad || count != 0 || sg_get_error() != SG_ERROR_PARSE || !values(row, 1, 150)) {
            fprintf(stderr, "FAIL: absent legacy page row replaced valid sample\n");
            failed = 1;
        }
    }
    armed = 0;
    sg_shutdown();
    return failed;
}
