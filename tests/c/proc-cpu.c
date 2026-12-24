/* Linux regression driver for cpu_percent in sg_get_process_stats().
 * libstatgrab divides a process's CPU ticks by its age, which is
 * /proc/uptime (seconds with hundredths) in clock ticks minus the start
 * tick in /proc/PID/stat. The driver supplies both proc files and the
 * clock-tick rate using linker wrappers, then checks the collector. */
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <statgrab.h>

FILE *__real_fopen(const char *path, const char *mode);

static const char *uptime_text;
static long clock_ticks = 100;
long __real_sysconf(int name);

long __wrap_sysconf(int name)
{
	return name == _SC_CLK_TCK ? clock_ticks : __real_sysconf(name);
}
static char stat_path[64];
static char stat_text[256];

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/uptime") == 0) {
		/* fmemopen() of zero bytes returned NULL in the ubuntu-22.04
		 * ASan job, so the empty file comes from /dev/null. */
		if (uptime_text[0] == '\0') {
			return __real_fopen("/dev/null", mode);
		}
		return fmemopen((void *)uptime_text, strlen(uptime_text), mode);
	}
	if (strcmp(path, stat_path) == 0) {
		return fmemopen(stat_text, strlen(stat_text), mode);
	}
	return __real_fopen(path, mode);
}

struct row {
	const char *uptime;
	unsigned long long start;
	unsigned long ticks;
	double want;   /* NAN: expect SG_ERROR_PARSE */
	long hz;
};

static const struct row rows[] = {
	{"100.90 5.00\n", 10050, 20, 50.0, 100},  /* started this second */
	{"102.95 5.00\n", 10000, 59, 20.0, 100},  /* 2.95 s old, not 2 s */
	{"100.99 5.00\n", 10098, 1, 100.0, 100},  /* one tick old */
	{"100.99 5.00\n", 10099, 1, 0.0, 100},    /* started this tick */
	{"100.50 5.00\n", 10051, 1, 0.0, 100},    /* start after uptime */
	{"100.00 5.00\n", 9900, 50, 50.0, 100},   /* whole second */
	{"100 5\n", 9900, 50, 50.0, 100},         /* no hundredths */
	{"100.07", 9907, 100, 100.0, 100},         /* end of input after digits */
	{"abc\n", 9900, 50, NAN, 100},            /* malformed */
	{"", 9900, 50, NAN, 100},                 /* empty */
	{"100.80 5.00\n", 25150, 25, 50.0, 250},
	{"100.25 5.00\n", 102144, 128, 25.0, 1024},
	{"100.25 5.00\n", 102655, 1, 100.0, 1024}, /* one tick old */
	{"100.25 5.00\n", 102656, 1, 0.0, 1024},   /* same tick */
	{"100.25 5.00\n", 102657, 1, 0.0, 1024},   /* future tick */
	{"100.01 5.00\n", 102400, 1, 9.765625, 1024}, /* fractional tick */
	{"100 5\n", 101376, 512, 50.0, 1024},       /* no hundredths */
	{"102.95 5.00\n", 100000, 590, 20.0, 1000},
	{"100.25 5.00\n", 256, 512, 0.5, 1024},     /* long-lived process */
	{"100000000.25 5.00\n", 102399999744, 128, 25.0, 1024}, /* long uptime */
	{"100.90 5.00\n", 10050, 20, 50.0, -1},    /* unavailable rate: old fallback */
};

int main(void)
{
	size_t i, j, n;
	int failed = 0;
	pid_t me = getpid();

	snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", (int)me);
	if (sg_init(0) != SG_ERROR_NONE) {
		printf("FAIL: sg_init: %s\n", sg_str_error(sg_get_error()));
		return 1;
	}
	for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
		const struct row *r = &rows[i];
		const sg_process_stats *ps, *row = NULL;

		clock_ticks = r->hz;
		uptime_text = r->uptime;
		snprintf(stat_text, sizeof(stat_text),
			"%d (cpu) R %d %d %d 0 -1 4194304 0 0 0 0 %lu 0 0 0 20 0 1 0 %llu 1000 10 "
			"0 0 0 0 0 0 0 0 0 0 0 0 0 17 0\n",
			(int)me, (int)getppid(), (int)getpgrp(), (int)getsid(0),
			r->ticks, r->start);
		ps = sg_get_process_stats(&n);
		if (isnan(r->want)) {
			if (ps != NULL || sg_get_error() != SG_ERROR_PARSE) {
				printf("FAIL row %zu: expected SG_ERROR_PARSE, got %s\n", i,
					ps ? "a result" : sg_str_error(sg_get_error()));
				failed = 1;
			} else {
				printf("ok row %zu: parse error\n", i);
			}
			continue;
		}
		if (ps == NULL) {
			printf("FAIL row %zu: sg_get_process_stats: %s\n", i, sg_str_error(sg_get_error()));
			failed = 1;
			continue;
		}
		for (j = 0; j < n; j++) {
			if (ps[j].pid == me) {
				row = &ps[j];
				break;
			}
		}
		/* fabs(NaN - want) > 1e-9 is false, so a NaN result would pass
		 * the tolerance check; reject nonfinite results first. */
		if (row == NULL || !isfinite(row->cpu_percent)
				|| fabs(row->cpu_percent - r->want) > 1e-9) {
			printf("FAIL row %zu: cpu_percent %g, expected %g\n", i,
				row ? row->cpu_percent : NAN, r->want);
			failed = 1;
			continue;
		}
		printf("ok row %zu: %g\n", i, row->cpu_percent);
	}
	sg_shutdown();
	return failed;
}
