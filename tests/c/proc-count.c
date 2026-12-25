/* Linux regression driver for sg_get_process_count(). It serves a fake
 * /proc with one directory per case, each with a stat record, a status
 * and a cmdline file, and checks that the count tallies the same rows by
 * state as sg_get_process_stats() and that it opens no status or cmdline
 * file. Two cases leave out the status or the cmdline file: the list skips
 * those rows and the count still includes them (LOCAL_PATCHES.md, 0019). */
#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <statgrab.h>

#ifndef PROC_COUNT_OPEN
#define PROC_COUNT_OPEN open
#endif
#ifndef PROC_COUNT_FOPEN
#define PROC_COUNT_FOPEN fopen
#endif
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define WRAP(f) CAT(__wrap_, f)
#define REAL(f) CAT(__real_, f)

#define TAIL " 1 2 3 0 -1 4194560 10 0 0 0 5 6 0 0 20 0 1 0 100 4096 50 18446744073709551615 1 1 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0\n"
#define READ_BUF 4095 /* sizeof(read_buf) - 1 in process_stats.c */

enum { RUN, SLEEP, STOP, ZOMBIE, UNKNOWN, SKIPPED };
enum { BOTH_FILES, NO_STATUS, NO_CMDLINE };

static const struct {
	const char *label, *record; /* record NULL: no stat file; a record
	                             * that starts with '!' is written without its PID */
	int want;
	long pad_to; /* > 0: pad the record with " 0" fields to this length */
	int side; /* NO_STATUS or NO_CMDLINE: the list skips the row, the count keeps it */
} cases[] = {
	{"running", "(r) R" TAIL, RUN, 0},
	{"sleeping", "(s) S" TAIL, SLEEP, 0},
	{"disk sleep", "(d) D" TAIL, STOP, 0},
	{"stopped", "(t) T" TAIL, STOP, 0},
	{"zombie", "(z) Z" TAIL, ZOMBIE, 0},
	/* Two idle rows and one traced, so swapping their states shows. */
	{"idle kernel thread", "(i) I" TAIL, SLEEP, 0},
	{"second idle kernel thread", "(j) I" TAIL, SLEEP, 0},
	{"tracing stop", "(t) t" TAIL, STOP, 0},
	{"dead", "(x) X" TAIL, UNKNOWN, 0},
	{"name with ') R 1 2'", "(a) R 1 2) S" TAIL, SLEEP, 0},
	{"name with a newline", "(a\nb) R" TAIL, RUN, 0},
	{"two spaces before a field (scanf form)", "(w) S  1 2 3 0 -1 4194560 10 0 0 0 5 6 0 0 20 0 1 0 100 4096 50 0\n", SLEEP, 0},
	{"record cut after the state", "(c) S 1\n", SKIPPED, 0},
	{"no closing parenthesis", "(c S" TAIL, SKIPPED, 0},
	{"empty record", "", SKIPPED, 0},
	{"'(' after the last ')'", "x) S 1 2 3 0 -1 4194560 10 0 0 0 5 6 0 0 20 0 1 0 100 4096 50 0 (y\n", SKIPPED, 0},
	{"no stat file", NULL, SKIPPED, 0},
	{"PID not a number", "!x (n) S" TAIL, SKIPPED, 0},
	{"record one byte under the buffer", "(p) S" TAIL, SLEEP, READ_BUF - 1},
	{"record the buffer's length", "(p) S" TAIL, SLEEP, READ_BUF},
	{"record one byte over the buffer", "(p) S" TAIL, SLEEP, READ_BUF + 1},
	{"stat readable, no status file", "(u) S" TAIL, SLEEP, 0, NO_STATUS},
	{"stat readable, no cmdline file", "(v) R" TAIL, RUN, 0, NO_CMDLINE},
};
#define NCASES (sizeof(cases) / sizeof(cases[0]))
#define FIRST_PID 4100

static char root[64];
static int counting, side_opens;

/* Paths under /proc/<digit> go to the fake tree; others are untouched. */
static const char *redirect(const char *path, char *buf, size_t size)
{
	if (root[0] && strncmp(path, "/proc/", 6) == 0 && path[6] >= '0' && path[6] <= '9') {
		size_t n = strlen(path);
		if (counting && ((n > 7 && strcmp(path + n - 7, "/status") == 0)
				|| (n > 8 && strcmp(path + n - 8, "/cmdline") == 0))) {
			++side_opens;
		}
		snprintf(buf, size, "%s%s", root, path + 5);
		return buf;
	}
	return path;
}

DIR *__real_opendir(const char *);
DIR *__wrap_opendir(const char *path)
{
	return __real_opendir(root[0] && strcmp(path, "/proc") == 0 ? root : path);
}

int REAL(PROC_COUNT_OPEN)(const char *, int, ...);
int WRAP(PROC_COUNT_OPEN)(const char *path, int flags, ...)
{
	char buf[256];
	mode_t mode = 0;

	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		mode = (mode_t)va_arg(ap, int);
		va_end(ap);
	}
	return REAL(PROC_COUNT_OPEN)(redirect(path, buf, sizeof(buf)), flags, mode);
}

FILE *REAL(PROC_COUNT_FOPEN)(const char *, const char *);
FILE *WRAP(PROC_COUNT_FOPEN)(const char *path, const char *mode)
{
	char buf[256];
	return REAL(PROC_COUNT_FOPEN)(redirect(path, buf, sizeof(buf)), mode);
}

static int put(const char *dir, const char *name, const char *data, size_t len)
{
	char path[256];
	FILE *f;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = REAL(PROC_COUNT_FOPEN)(path, "w");
	if (f == NULL || fwrite(data, 1, len, f) != len || fclose(f) != 0) {
		perror(path);
		return 1;
	}
	return 0;
}

static int build_tree(void)
{
	static const char status[] = "Name:\tp\nUid:\t1\t1\t1\t1\nGid:\t1\t1\t1\t1\n"
		"voluntary_ctxt_switches:\t1\nnonvoluntary_ctxt_switches:\t1\n";
	char dir[128], record[READ_BUF + 64];
	size_t i, len;

	static const char root_template[] = "/tmp/proc-count-XXXXXX";

	memcpy(root, root_template, sizeof(root_template));
	if (mkdtemp(root) == NULL) {
		perror("mkdtemp");
		return 1;
	}
	snprintf(dir, sizeof(dir), "%s/self", root); /* not a PID: never read */
	if (mkdir(dir, 0700) != 0) {
		perror(dir);
		return 1;
	}
	for (i = 0; i < NCASES; i++) {
		snprintf(dir, sizeof(dir), "%s/%d", root, FIRST_PID + (int)i);
		if (mkdir(dir, 0700) != 0) {
			perror(dir);
			return 1;
		}
		if ((cases[i].side != NO_STATUS && put(dir, "status", status, sizeof(status) - 1))
				|| (cases[i].side != NO_CMDLINE && put(dir, "cmdline", "p", 2))) {
			return 1;
		}
		if (cases[i].record == NULL) {
			continue;
		}
		if (cases[i].record[0] == '!') {
			len = (size_t)snprintf(record, sizeof(record), "%s", cases[i].record + 1);
		} else {
			len = (size_t)snprintf(record, sizeof(record), "%d %s", FIRST_PID + (int)i, cases[i].record);
		}
		if (cases[i].pad_to > 0) {
			len--; /* drop the newline, pad, then end with one */
			while (len + 1 < (size_t)cases[i].pad_to) {
				record[len++] = ' ';
				if (len + 1 < (size_t)cases[i].pad_to) {
					record[len++] = '0';
				}
			}
			record[len++] = '\n';
			if (len != (size_t)cases[i].pad_to) {
				printf("FAIL: %s: built %zu bytes\n", cases[i].label, len);
				return 1;
			}
		}
		if (put(dir, "stat", record, len)) {
			return 1;
		}
	}
	return 0;
}

static void remove_tree(void)
{
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s'", root);
	if (system(cmd) != 0) {
		fprintf(stderr, "could not remove %s\n", root);
	}
}

int main(void)
{
	unsigned long long want[SKIPPED] = {0}, rows[SKIPPED] = {0}, total = 0;
	unsigned long long listed[SKIPPED] = {0}, listed_total = 0;
	const sg_process_count *pc;
	const sg_process_stats *ps;
	size_t i, n;
	time_t t0, t1;
	int failed = 0;

	if (build_tree() != 0) {
		return 1;
	}
	for (i = 0; i < NCASES; i++) {
		if (cases[i].want != SKIPPED) {
			++want[cases[i].want];
			++total;
			if (cases[i].side == BOTH_FILES) {
				++listed[cases[i].want];
				++listed_total;
			}
		}
	}
	if (sg_init(0) != SG_ERROR_NONE) {
		printf("FAIL: sg_init: %s\n", sg_str_error(sg_get_error()));
		remove_tree();
		return 1;
	}

	ps = sg_get_process_stats(&n);
	if (ps == NULL) {
		printf("FAIL: sg_get_process_stats: %s\n", sg_str_error(sg_get_error()));
		failed = 1;
	} else {
		for (i = 0; i < n; i++) {
			int k = ps[i].state == SG_PROCESS_STATE_RUNNING ? RUN
				: ps[i].state == SG_PROCESS_STATE_SLEEPING ? SLEEP
				: ps[i].state == SG_PROCESS_STATE_STOPPED ? STOP
				: ps[i].state == SG_PROCESS_STATE_ZOMBIE ? ZOMBIE : UNKNOWN;
			++rows[k];
		}
		if (n != listed_total || memcmp(rows, listed, sizeof(listed)) != 0) {
			printf("FAIL: sg_get_process_stats rows %zu (R %llu S %llu T %llu Z %llu ? %llu), want %llu\n",
				n, rows[RUN], rows[SLEEP], rows[STOP], rows[ZOMBIE], rows[UNKNOWN], listed_total);
			failed = 1;
		} else {
			printf("ok sg_get_process_stats: %zu rows, none for the %llu processes without status or cmdline\n",
				n, total - listed_total);
		}
	}

	t0 = time(NULL);
	counting = 1;
	pc = sg_get_process_count();
	counting = 0;
	t1 = time(NULL);
	if (pc == NULL) {
		printf("FAIL: sg_get_process_count: %s\n", sg_str_error(sg_get_error()));
		failed = 1;
	} else if (pc->total != total || pc->running != want[RUN] || pc->sleeping != want[SLEEP]
			|| pc->stopped != want[STOP] || pc->zombie != want[ZOMBIE]
			|| pc->unknown != want[UNKNOWN]) {
		printf("FAIL: count total %llu R %llu S %llu T %llu Z %llu ? %llu, want %llu R %llu S %llu T %llu Z %llu ? %llu\n",
			(unsigned long long)pc->total, (unsigned long long)pc->running,
			(unsigned long long)pc->sleeping, (unsigned long long)pc->stopped,
			(unsigned long long)pc->zombie, (unsigned long long)pc->unknown,
			total, want[RUN], want[SLEEP], want[STOP], want[ZOMBIE], want[UNKNOWN]);
		failed = 1;
	} else if (pc->systime < t0 || pc->systime > t1) {
		printf("FAIL: count systime %lld outside %lld..%lld\n",
			(long long)pc->systime, (long long)t0, (long long)t1);
		failed = 1;
	} else {
		printf("ok sg_get_process_count: %llu processes, the rows plus the %llu without status or cmdline\n",
			(unsigned long long)pc->total, total - listed_total);
	}
	/* A second call starts its tally from zero. */
	if (pc != NULL) {
		unsigned long long first[6] = {pc->total, pc->running, pc->sleeping,
		                               pc->stopped, pc->zombie, pc->unknown};
		counting = 1;
		pc = sg_get_process_count();
		counting = 0;
		if (pc == NULL || pc->total != first[0] || pc->running != first[1]
				|| pc->sleeping != first[2] || pc->stopped != first[3]
				|| pc->zombie != first[4] || pc->unknown != first[5]) {
			printf("FAIL: second count total %llu, first %llu\n",
				pc ? (unsigned long long)pc->total : 0ULL, first[0]);
			failed = 1;
		} else {
			puts("ok second sg_get_process_count: same tally");
		}
	}
	if (side_opens != 0) {
		printf("FAIL: sg_get_process_count opened %d status or cmdline files\n", side_opens);
		failed = 1;
	} else {
		puts("ok sg_get_process_count read only stat records");
	}

	sg_shutdown();
	remove_tree();
	return failed;
}
