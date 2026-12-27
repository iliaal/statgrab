/* Preserve the read error even when fscanf converted a partial uptime. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <unistd.h>
#include <statgrab.h>

#ifndef IO_FOPEN
#define IO_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

static const char *input;
static size_t offset;
static int armed, fault, opened, closed, faults;
static char stat_path[64], stat_text[256];
FILE *REAL(IO_FOPEN)(const char *, const char *);

static ssize_t read_fixture(void *cookie, char *buf, size_t size)
{
    (void)cookie;
    size_t remaining = strlen(input) - offset;
    if (!remaining && fault) {
        ++faults;
        errno = EIO;
        return -1;
    }
    if (size > remaining) size = remaining;
    memcpy(buf, input + offset, size);
    offset += size;
    return (ssize_t)size;
}

static int close_fixture(void *cookie)
{
    (void)cookie;
    ++closed;
    errno = EINVAL; /* A close must not replace the original EIO. */
    return 0;
}

FILE *WRAP(IO_FOPEN)(const char *path, const char *mode)
{
    if (armed && !strcmp(path, "/proc/uptime")) {
        offset = 0;
        cookie_io_functions_t io = { .read = read_fixture, .close = close_fixture };
        FILE *f = fopencookie(NULL, mode, io);
        if (!f) abort();
        ++opened;
        return f;
    }
    if (armed && !strcmp(path, stat_path))
        return fmemopen(stat_text, strlen(stat_text), mode);
    return REAL(IO_FOPEN)(path, mode);
}

long __real_sysconf(int name);
long __wrap_sysconf(int name)
{
    return name == _SC_CLK_TCK ? 100 : __real_sysconf(name);
}

struct row {
    const char *input;
    int fault;
    int host_error, process_error;
    long uptime;
    double cpu;
};

static const struct row rows[] = {
    {"", 1, 1, 1, 0, 0},
    {"1", 1, 1, 1, 0, 0},
    {"100", 1, 1, 1, 0, 0},
    {"100 ", 1, 1, 0, 100, 50},
    {"100 5", 1, 1, 0, 100, 50},
    {"100.", 1, 0, 1, 100, 0},
    {"100.0", 1, 0, 1, 100, 0},
    {"100.25 ", 1, 0, 0, 100, 40},
    {"100.25 5.00\n", 1, 0, 0, 100, 40},
    {"100.25 5.00\n", 0, 0, 0, 100, 40},
    {"100.25", 0, 0, 0, 100, 40},
    {"100", 0, 0, 0, 100, 50},
    {"100.", 0, 0, 0, 100, 50},
    {"100.0", 0, 0, 0, 100, 50},
    {"100 5", 0, 0, 0, 100, 50},
    {"100\t5", 0, 0, 0, 100, 50},
    {" 100.25", 0, 0, 0, 100, 40},
    {"100x", 0, 0, 0, 100, 50},
    {"abc", 0, 2, 2, 0, 0},
    {"", 0, 2, 2, 0, 0},
};

static int check_row(int api, size_t i, const struct row *r, pid_t me)
{
    int fail = 0;
    const int want_error = api < 2 ? r->host_error : r->process_error;
    opened = closed = faults = 0;
    input = r->input;
    fault = r->fault;
    size_t n = 99;
    void *result;
    if (api < 2)
        result = api == 0 ? sg_get_host_info(&n) : sg_get_host_info_r(&n);
    else
        result = api == 2 ? sg_get_process_stats(&n) : sg_get_process_stats_r(&n);
    sg_error_details err = {0};
    sg_get_error_details(&err);
    int ok = opened == 1 && closed == 1;
    if (want_error) {
        ok = ok && !result && n == 0 && err.error == SG_ERROR_PARSE;
        if (want_error == 1)
            ok = ok && faults > 0 && err.errno_value == EIO &&
                err.error_arg && !strcmp(err.error_arg, "/proc/uptime");
        else
            ok = ok && faults == 0;
    } else {
        ok = ok && result && n > 0 && faults == 0;
        if (result && api < 2)
            ok = ok && n == 1 && ((sg_host_info *)result)->uptime == r->uptime;
        else if (result) {
            const sg_process_stats *ps = result;
            size_t j;
            for (j = 0; j < n; ++j) if (ps[j].pid == me) break;
            ok = ok && j < n && isfinite(ps[j].cpu_percent) &&
                fabs(ps[j].cpu_percent - r->cpu) < 1e-9;
        }
    }
    if (!ok) {
        fprintf(stderr, "FAIL api=%d row=%zu result=%p n=%zu err=%d errno=%d opens=%d closes=%d faults=%d\n",
            api, i, result, n, err.error, err.errno_value, opened, closed, faults);
        fail = 1;
    }
    if (result && (api & 1)) sg_free_stats_buf(result);
    return fail;
}

int main(void)
{
    int fail = 0;
    pid_t me = getpid();
    snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", (int)me);
    snprintf(stat_text, sizeof(stat_text),
        "%d (cpu) R %d %d %d 0 -1 4194304 0 0 0 0 50 0 0 0 20 0 1 0 9900 1000 10 "
        "0 0 0 0 0 0 0 0 0 0 0 0 0 17 0\n",
        (int)me, (int)getppid(), (int)getpgrp(), (int)getsid(0));
    if (sg_init(1) != SG_ERROR_NONE) return 2;
    armed = 1;
    for (int api = 0; api < 4; ++api) {
        for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); ++i) {
            fail |= check_row(api, i, &rows[i], me);
        }
        /* Generated legitimate producer values and accepted input shapes. */
        for (long sec = 100; sec < 116; ++sec) {
            for (int shape = 0; shape < 5; ++shape) {
                char data[64];
                unsigned cs = (unsigned)(sec * 13 % 100);
                struct row r = { .input = data, .uptime = sec };
                switch (shape) {
                case 0: snprintf(data, sizeof(data), "%ld.%02u 5.00\n", sec, cs); break;
                case 1: snprintf(data, sizeof(data), " %ld.%02u", sec, cs); break;
                case 2: snprintf(data, sizeof(data), "%ld", sec); cs = 0; break;
                case 3: snprintf(data, sizeof(data), "%ld\t5", sec); cs = 0; break;
                default: snprintf(data, sizeof(data), "%ldx", sec); cs = 0; break;
                }
                r.cpu = 5000.0 / (sec * 100.0 + cs - 9900.0);
                fail |= check_row(api, 20 + (size_t)(sec - 100) * 5 + shape, &r, me);
            }
        }
    }
    /* Linux count-only path intentionally never reads uptime. */
    opened = 0;
    input = "";
    fault = 1;
    if (!sg_get_process_count() || opened != 0) fail = 1;
    armed = 0;
    sg_shutdown();
    return fail;
}
