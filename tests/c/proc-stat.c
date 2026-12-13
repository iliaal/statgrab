/* Linux regression driver for the /proc/PID/stat fields that
 * sg_get_process_stats() reads after the name. Each case serves this
 * process's stat record from memory and checks its row, and whether the
 * record took the single-space fast path or the original scanf format. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <statgrab.h>

/* Fields 3 to 24: state ppid pgrp session tty tpgid flags minflt cminflt
 * majflt cmajflt utime stime cutime cstime priority nice threads itreal
 * starttime vsize rss; the kernel writes 28 more after them. */
#define TAIL " 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n"

static const struct {
	const char *label, *fields;
	int present, scans;
	sg_process_state state;
	pid_t parent, pgid, sessid;
	int nice;
	unsigned long long size, rss;
	long long cpu_ticks;
} cases[] = {
	{"ordinary record", " S 1 2 3 34816 -1 4194560 10 0 0 0 250 150 0 0 25 5 1 0 1000 123456789 42" TAIL,
	 1, 0, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 5, 123456789ULL, 42, 400},
	{"negative nice and counters", " R 1 2 3 0 -1 0 0 0 0 0 0 0 -7 -8 0 -20 1 0 5 0 0" TAIL,
	 1, 0, SG_PROCESS_STATE_RUNNING, 1, 2, 3, -20, 0, 0, 0},
	{"nine-digit pid field", " S 999999999 2 3 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0 5 0 0" TAIL,
	 1, 0, SG_PROCESS_STATE_SLEEPING, 999999999, 2, 3, 0, 0, 0, 0},
	{"ten-digit pid field", " S 1000000000 2 3 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0 5 0 0" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1000000000, 2, 3, 0, 0, 0, 0},
	{"nineteen-digit vsize", " S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0 5 9999999999999999999 7" TAIL,
	 1, 0, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 0, 9999999999999999999ULL, 7, 0},
	{"twenty-digit vsize", " S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 0 1 0 5 18446744073709551615 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 0, 18446744073709551615ULL, 7, 0},
	{"no space before state", "S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"letter before state", "RS 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 0, 1, 0, 0, 0, 0, 0, 0, 0, 0},
	{"state after space and tab", " \t 1 2 3 4 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_UNKNOWN, 2, 3, 4, 4, 64, 7, 0},
	{"two spaces before state", "  S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"two spaces between fields", " S 1  2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"tab between fields", " S 1\t2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"plus sign", " S +1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"minus on unsigned flags", " S 1 2 3 0 0 -1 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7" TAIL,
	 1, 1, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"ends after rss", " S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64 7",
	 1, 0, SG_PROCESS_STATE_SLEEPING, 1, 2, 3, 4, 64, 7, 0},
	{"ends before rss", " S 1 2 3 0 0 0 0 0 0 0 0 0 0 0 0 4 1 0 5 64",
	 0, 1, 0, 0, 0, 0, 0, 0, 0, 0},
	{"letter in a field", " S 1 2 3 0 0 0 0 0 0 0 x 0 0 0 0 4 1 0 5 64 7" TAIL,
	 0, 1, 0, 0, 0, 0, 0, 0, 0, 0},
};

static char stat_path[64];
static char record[512];
static unsigned scans;

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, stat_path) == 0) {
		return fmemopen(record, strlen(record), mode);
	}
	return __real_fopen(path, mode);
}

/* Count only scans of this record's fields after the name; other
 * processes' records go through the same reader. */
int PROC_STAT_SCANF_WRAPPER(const char *line, const char *format, ...)
{
	if (strstr(format, "%llu %llu %llu") != NULL
	    && strcmp(line, strrchr(record, ')') + 1) == 0) {
		++scans;
	}
	va_list args;
	va_start(args, format);
	int parsed = vsscanf(line, format, args);
	va_end(args);
	return parsed;
}

int main(void)
{
	long ticks = sysconf(_SC_CLK_TCK);
	long page = sysconf(_SC_PAGESIZE);
	pid_t me = getpid();
	int bad = 0;

	snprintf(stat_path, sizeof(stat_path), "/proc/%d/stat", (int) me);
	if (sg_init(0) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: sg_init\n");
		return 1;
	}
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const sg_process_stats *ps, *row = NULL;
		size_t n = 0;

		snprintf(record, sizeof(record), "%d (proc-stat)%s", (int) me, cases[i].fields);
		scans = 0;
		ps = sg_get_process_stats(&n);
		if (ps == NULL) {
			fprintf(stderr, "FAIL: %s: %s\n", cases[i].label, sg_str_error(sg_get_error()));
			bad = 1;
			continue;
		}
		for (size_t j = 0; j < n; j++) {
			if (ps[j].pid == me) {
				row = &ps[j];
			}
		}
		if (scans != (unsigned) cases[i].scans) {
			fprintf(stderr, "FAIL: %s: expected %d scanf calls, got %u\n",
			        cases[i].label, cases[i].scans, scans);
			bad = 1;
		}
		if (!cases[i].present) {
			if (row != NULL) {
				fprintf(stderr, "FAIL: %s: row should be left out\n", cases[i].label);
				bad = 1;
			}
			continue;
		}
		if (row == NULL) {
			fprintf(stderr, "FAIL: %s: no row for this process\n", cases[i].label);
			bad = 1;
			continue;
		}
		if (row->parent != cases[i].parent || row->pgid != cases[i].pgid
		    || row->sessid != cases[i].sessid || row->nice != cases[i].nice
		    || row->proc_size != cases[i].size
		    || row->proc_resident != (cases[i].rss + 3) * (unsigned long long) page
		    || row->time_spent != cases[i].cpu_ticks / ticks
		    || row->state != cases[i].state) {
			fprintf(stderr, "FAIL: %s: parent %d pgid %d sessid %d nice %d size %llu resident %llu time %lld state %d\n",
			        cases[i].label, (int) row->parent, (int) row->pgid, (int) row->sessid,
			        row->nice, row->proc_size, row->proc_resident,
			        (long long) row->time_spent, (int) row->state);
			bad = 1;
		}
	}
	sg_shutdown();
	if (!bad) {
		puts("PASS: Linux /proc/PID/stat fields match on the fast and scanf paths");
	}
	return bad;
}
