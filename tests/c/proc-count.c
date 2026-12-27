/* Linux regression driver for sg_get_process_count(). It serves a fake
 * /proc with one directory per case, each with a stat record, a status
 * and a cmdline file, and checks that the count tallies the same rows by
 * state as sg_get_process_stats() and that it opens no status or cmdline
 * file. Two cases leave out the status or the cmdline file: the list skips
 * those rows and the count still includes them (LOCAL_PATCHES.md, 0019).
 * Additional per-PID read faults must not turn a partial stat record into
 * a row/count or an interrupted status scan into invented context switches. */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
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
enum { NO_FAULT, STAT_EIO, STAT_EIO_EMPTY, STATUS_EIO, STATUS_RETRY, STATUS_EOF, STATUS_LARGE_EIO };

static const struct {
	const char *label, *record; /* record NULL: no stat file; a record
	                             * that starts with '!' is written without its PID */
	int want;
	long pad_to; /* > 0: pad the record with " 0" fields to this length */
	int side; /* NO_STATUS or NO_CMDLINE: the list skips the row, the count keeps it */
	int fault;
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
	{"stat EIO after parseable prefix", "(fault) R" TAIL, SKIPPED, 0, BOTH_FILES, STAT_EIO},
	{"stat EIO after scanf prefix", "(fault) S  1 2 3 0 -1 4194560 10 0 0 0 5 6 0 0 20 0 1 0 100 4096 50 0", SKIPPED, 0, BOTH_FILES, STAT_EIO},
	{"stat EIO before bytes", "(fault) R" TAIL, SKIPPED, 0, BOTH_FILES, STAT_EIO_EMPTY},
	{"status persistent EIO after IDs and partial counter", "(fault) S" TAIL, SLEEP, 0, BOTH_FILES, STATUS_EIO},
	{"status EIO recovered by rewind", "(retry) R" TAIL, RUN, 0, BOTH_FILES, STATUS_RETRY},
	{"status clean EOF without counters", "(eof) S" TAIL, SLEEP, 0, BOTH_FILES, STATUS_EOF},
	{"status full buffer then fallback EIO", "(fault) R" TAIL, RUN, 0, BOTH_FILES, STATUS_LARGE_EIO},
};
#define NCASES (sizeof(cases) / sizeof(cases[0]))
#define FIRST_PID 4100

static char root[64];
static int counting, side_opens, disable_faults;
static int fault_fd = -1, raw_fault, raw_reads, stream_faults, raw_faults, streams, closes, rewinds;

static int case_for(const char *path, const char *field)
{
	int pid = 0, length = 0;
	if (sscanf(path, "/proc/%d/%n", &pid, &length) != 1 || length == 0
	    || strcmp(path + length, field) != 0 || pid < FIRST_PID
	    || (size_t)(pid - FIRST_PID) >= NCASES)
		return -1;
	return pid - FIRST_PID;
}

static const char complete_status[] = "Name:\tp\nUid:\t1\t1\t1\t1\nGid:\t1\t1\t1\t1\n"
	"voluntary_ctxt_switches:\t11\nnonvoluntary_ctxt_switches:\t13\n";
static const char partial_status[] = "Name:\tp\nUid:\t1\t1\t1\t1\nGid:\t1\t1\t1\t1\n"
	"voluntary_ctxt_switches:\t1";

struct fixture {
	char data[8192];
	size_t length, offset;
	int fault, retried;
};

static ssize_t fixture_read(void *cookie, char *buf, size_t size)
{
	struct fixture *f = cookie;
	if (f->offset == f->length && f->fault != STATUS_EOF
	    && !(f->fault == STATUS_RETRY && f->retried)) {
		++stream_faults;
		errno = EIO;
		return -1;
	}
	if (size > f->length - f->offset)
		size = f->length - f->offset;
	memcpy(buf, f->data + f->offset, size);
	f->offset += size;
	return (ssize_t)size;
}

static int fixture_seek(void *cookie, off64_t *offset, int whence)
{
	struct fixture *f = cookie;
	if (whence != SEEK_SET || *offset != 0) {
		errno = EINVAL;
		return -1;
	}
	f->offset = 0;
	f->retried = 1;
	++rewinds;
	if (f->fault == STATUS_RETRY) {
		strcpy(f->data, complete_status);
		f->length = strlen(f->data);
	}
	return 0;
}

static int fixture_close(void *cookie)
{
	++closes;
	free(cookie);
	return 0;
}

static FILE *fault_stream(int index, int stat_file, const char *mode)
{
	struct fixture *f = calloc(1, sizeof(*f));
	cookie_io_functions_t io = { .read = fixture_read, .seek = fixture_seek,
	                            .close = fixture_close };
	if (f == NULL)
		abort();
	f->fault = cases[index].fault;
	if (stat_file) {
		if (f->fault != STAT_EIO_EMPTY)
			snprintf(f->data, sizeof(f->data), "%d %s", FIRST_PID + index, cases[index].record);
	} else {
		if (f->fault == STATUS_LARGE_EIO) {
			while (strlen(f->data) < READ_BUF)
				strcat(f->data, "VmSize:\t1234 kB\n");
			strcat(f->data, partial_status);
		} else {
			strcpy(f->data, partial_status);
		}
		if (f->fault == STATUS_EOF)
			f->data[strstr(f->data, "voluntary_ctxt_switches:") - f->data] = '\0';
	}
	f->length = strlen(f->data);
	FILE *stream = fopencookie(f, mode, io);
	if (stream == NULL)
		abort();
	++streams;
	return stream;
}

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
	int fd = REAL(PROC_COUNT_OPEN)(redirect(path, buf, sizeof(buf)), flags, mode);
	int index = case_for(path, "stat");
	fault_fd = -1;
	if (!disable_faults && counting && fd >= 0 && index >= 0
	    && (cases[index].fault == STAT_EIO || cases[index].fault == STAT_EIO_EMPTY)) {
		fault_fd = fd;
		raw_fault = cases[index].fault;
		raw_reads = 0;
	}
	return fd;
}

static int inject_read_error(int fd)
{
	if (counting && fd == fault_fd && (raw_fault == STAT_EIO_EMPTY || raw_reads++ > 0)) {
		++raw_faults;
		errno = EIO;
		return 1;
	}
	return 0;
}

ssize_t __real_read(int, void *, size_t);
ssize_t __wrap_read(int fd, void *buf, size_t size)
{
	return inject_read_error(fd) ? -1 : __real_read(fd, buf, size);
}

/* Fortified glibc can route the bounded-buffer read through __read_chk
 * rather than read. Preserve its buffer-size argument on successful reads. */
#ifdef PROC_COUNT_READ_CHK
ssize_t __real___read_chk(int, void *, size_t, size_t);
ssize_t __wrap___read_chk(int fd, void *buf, size_t size, size_t buflen)
{
	return inject_read_error(fd) ? -1 : __real___read_chk(fd, buf, size, buflen);
}
#endif

FILE *REAL(PROC_COUNT_FOPEN)(const char *, const char *);
FILE *WRAP(PROC_COUNT_FOPEN)(const char *path, const char *mode)
{
	char buf[256];
	int index = case_for(path, "stat");
	if (!disable_faults && index >= 0 && (cases[index].fault == STAT_EIO || cases[index].fault == STAT_EIO_EMPTY))
		return fault_stream(index, 1, mode);
	index = case_for(path, "status");
	if (!disable_faults && index >= 0 && cases[index].fault >= STATUS_EIO)
		return fault_stream(index, 0, mode);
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
	sg_process_stats *ps;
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
			if (cases[i].side == BOTH_FILES && cases[i].fault != STATUS_EIO && cases[i].fault != STATUS_LARGE_EIO) {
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

	for (int owned = 0; owned < 2; ++owned) {
		ps = owned ? sg_get_process_stats_r(&n) : sg_get_process_stats(&n);
		memset(rows, 0, sizeof(rows));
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
				int index = (int)ps[i].pid - FIRST_PID;
				if (index >= 0 && (size_t)index < NCASES) {
					if (cases[index].want == SKIPPED || cases[index].fault == STATUS_EIO
					    || cases[index].fault == STATUS_LARGE_EIO) {
						printf("FAIL: published %s\n", cases[index].label);
						failed = 1;
					}
					if (cases[index].fault == STATUS_RETRY
					    && (ps[i].voluntary_context_switches != 11 || ps[i].involuntary_context_switches != 13)) {
						puts("FAIL: status rewind did not recover full counters");
						failed = 1;
					}
					if (cases[index].fault == STATUS_EOF && ps[i].context_switches != 0) {
						puts("FAIL: clean EOF optional counters changed");
						failed = 1;
					}
				}
			}
			if (n != listed_total || memcmp(rows, listed, sizeof(listed)) != 0) {
				printf("FAIL: sg_get_process_stats rows %zu (R %llu S %llu T %llu Z %llu ? %llu), want %llu\n",
					n, rows[RUN], rows[SLEEP], rows[STOP], rows[ZOMBIE], rows[UNKNOWN], listed_total);
				failed = 1;
			} else {
				printf("ok %s process list: %zu rows, none for the %llu processes with unavailable or failed status/cmdline\n",
					owned ? "owned" : "borrowed", n, total - listed_total);
			}
		}

		if (!owned && ps != NULL) {
			const sg_process_count *tally = sg_get_process_count_of(sg_last_process_count);
			if (tally == NULL || tally->total != listed_total || tally->running != listed[RUN]
			    || tally->sleeping != listed[SLEEP] || tally->stopped != listed[STOP]
			    || tally->zombie != listed[ZOMBIE] || tally->unknown != listed[UNKNOWN]) {
				puts("FAIL: count derived from the filtered borrowed list");
				failed = 1;
			}
		}
		if (owned && ps != NULL)
			sg_free_process_stats(ps);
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
		printf("ok sg_get_process_count: %llu processes, the rows plus the %llu with unavailable or failed status/cmdline\n",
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

	if (streams != closes || stream_faults < 10 || raw_faults != 6 || rewinds < 4) {
		printf("FAIL: interposition streams %d/%d, stream faults %d, raw faults %d, rewinds %d\n",
		       streams, closes, stream_faults, raw_faults, rewinds);
		failed = 1;
	} else {
		printf("ok observed %d stream and %d raw read faults; closed %d streams\n",
		       stream_faults, raw_faults, closes);
	}
	/* A later successful read must not retain an incomplete previous row or tally. */
	disable_faults = 1;
	ps = sg_get_process_stats(&n);
	if (ps == NULL || n != listed_total + 5) {
		printf("FAIL: recovered process list has %zu rows, want %llu\n", ps ? n : 0, listed_total + 5);
		failed = 1;
	}
	counting = 1;
	pc = sg_get_process_count();
	counting = 0;
	if (pc == NULL || pc->total != total + 3) {
		puts("FAIL: recovered process count");
		failed = 1;
	}
	else
		puts("ok recovered process list and count");
	sg_shutdown();
	remove_tree();
	return failed;
}
