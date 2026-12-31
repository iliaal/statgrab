/* Linux regression driver for the /proc/PID/status fields that
 * sg_get_process_stats() reads: Uid, Gid and the two context-switch
 * counts. Each case serves this process's status file from memory and
 * checks both borrowed and owned getters, how many lines took the original
 * scanf format, and whether the file was read whole or line by line. */
#define _GNU_SOURCE
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <statgrab.h>

#define HEAD "Name:\tproc-status\nUmask:\t0022\nState:\tR (running)\n"
#define IDS "Uid:\t1000\t1001\t1002\t1003\nGid:\t2000\t2001\t2002\t2003\n"
#define CTXT "voluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n"
#define READ_BUF 4095 /* READBUF_LENGTH in process_stats.c */

static const struct {
	const char *label, *head, *body;
	long pad_before, pad_after; /* total file length when > 0 */
	int fail_reads, present, scans, line_reader;
	unsigned uid, euid, gid, egid;
	unsigned long long vol, invol;
	size_t head_len; /* 0: strlen(head) */
} cases[] = {
	{"ordinary record", HEAD, IDS CTXT, 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 7, 3},
	{"two ids only", HEAD, "Uid:\t5\t6\nGid:\t7\t8\n" CTXT, 0, 0, 0, 1, 0, 0, 5, 6, 7, 8, 7, 3},
	{"nine-digit ids", HEAD, "Uid:\t999999999\t999999998\t0\t0\nGid:\t1\t2\t0\t0\n" CTXT,
	 0, 0, 0, 1, 0, 0, 999999999, 999999998, 1, 2, 7, 3},
	{"ten-digit ids", HEAD, "Uid:\t4294967294\t4294967293\t0\t0\nGid:\t1\t2\t0\t0\n" CTXT,
	 0, 0, 0, 1, 1, 0, 4294967294u, 4294967293u, 1, 2, 7, 3},
	{"overlong id", HEAD, "Uid:\t99999999999999999999999\t5\t0\t0\nGid:\t1\t2\t0\t0\n" CTXT,
	 0, 0, 0, 1, 1, 0, 4294967295u, 5, 1, 2, 7, 3},
	{"space after key", HEAD, "Uid: 5 6 7 8\nGid:\t1\t2\t0\t0\n" CTXT, 0, 0, 0, 1, 1, 0, 5, 6, 1, 2, 7, 3},
	{"no tab after key", HEAD, "Uid:95\t6\t7\t8\nGid:\t1\t2\t0\t0\n" CTXT, 0, 0, 0, 1, 1, 0, 95, 6, 1, 2, 7, 3},
	{"two tabs after key", HEAD, "Uid:\t\t5\t6\nGid:\t1\t2\t0\t0\n" CTXT, 0, 0, 0, 1, 1, 0, 5, 6, 1, 2, 7, 3},
	{"plus sign", HEAD, "Uid:\t+5\t6\nGid:\t1\t2\t0\t0\n" CTXT, 0, 0, 0, 1, 1, 0, 5, 6, 1, 2, 7, 3},
	{"minus before second id", HEAD, "Uid:\t5-6\t7\nGid:\t1\t2\t0\t0\n" CTXT,
	 0, 0, 0, 1, 1, 0, 5, 4294967290u, 1, 2, 7, 3},
	{"space after Gid key", HEAD, "Uid:\t5\t6\t0\t0\nGid: 7 8 0 0\n" CTXT, 0, 0, 0, 1, 1, 0, 5, 6, 7, 8, 7, 3},
	{"nineteen-digit count", HEAD, IDS "voluntary_ctxt_switches:\t9999999999999999999\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 9999999999999999999ULL, 3},
	{"twenty-digit count", HEAD, IDS "voluntary_ctxt_switches:\t18446744073709551615\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 1, 1, 0, 1000, 1001, 2000, 2001, 18446744073709551615ULL, 3},
	{"count above 64 bits", HEAD, IDS "voluntary_ctxt_switches:\t99999999999999999999\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 1, 1, 0, 1000, 1001, 2000, 2001, 18446744073709551615ULL, 3},
	{"no tab after count key", HEAD, IDS "voluntary_ctxt_switches:95\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 1, 1, 0, 1000, 1001, 2000, 2001, 95, 3},
	{"space after involuntary key", HEAD, IDS "voluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches: 4\n",
	 0, 0, 0, 1, 1, 0, 1000, 1001, 2000, 2001, 7, 4},
	{"no final newline", HEAD, IDS "voluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t4",
	 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 7, 4},
	{"no context switch lines", HEAD, IDS, 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 0, 0},
	{"only the involuntary count", HEAD, IDS "nonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 0, 0},
	{"missing real UID", HEAD, "Uid:\tbad\t6\nGid:\t1\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"missing real UID (line reader)", HEAD, "Uid:\tbad\t6\nGid:\t1\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"missing effective UID", HEAD, "Uid:\t5\nGid:\t1\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"missing effective UID (line reader)", HEAD, "Uid:\t5\nGid:\t1\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"missing real GID", HEAD, "Uid:\t5\t6\nGid:\tbad\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"missing real GID (line reader)", HEAD, "Uid:\t5\t6\nGid:\tbad\t2\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"missing effective GID", HEAD, "Uid:\t5\t6\nGid:\t7\tbad\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"missing effective GID (line reader)", HEAD, "Uid:\t5\t6\nGid:\t7\tbad\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"invalid voluntary count", HEAD, "Uid:\t5\t6\nGid:\t7\t8\nvoluntary_ctxt_switches:\tbad\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"invalid voluntary count (line reader)", HEAD, "Uid:\t5\t6\nGid:\t7\t8\nvoluntary_ctxt_switches:\tbad\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"invalid involuntary count", HEAD, "Uid:\t5\t6\nGid:\t7\t8\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\tbad\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"invalid involuntary count (line reader)", HEAD, "Uid:\t5\t6\nGid:\t7\t8\nvoluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\tbad\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"empty UID field", HEAD, "Uid:\t\nGid:\t7\t8\n" CTXT,
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"empty UID field (line reader)", HEAD, "Uid:\t\nGid:\t7\t8\n" CTXT,
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"empty GID field", HEAD, "Uid:\t5\t6\nGid:\t\n" CTXT,
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"empty GID field (line reader)", HEAD, "Uid:\t5\t6\nGid:\t\n" CTXT,
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"empty voluntary count", HEAD, IDS "voluntary_ctxt_switches:\t\nnonvoluntary_ctxt_switches:\t3\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"empty voluntary count (line reader)", HEAD, IDS "voluntary_ctxt_switches:\t\nnonvoluntary_ctxt_switches:\t3\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"empty involuntary count", HEAD, IDS "voluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t\n",
	 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0},
	{"empty involuntary count (line reader)", HEAD, IDS "voluntary_ctxt_switches:\t7\nnonvoluntary_ctxt_switches:\t\n",
	 6000, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0},
	{"no Uid line", HEAD, "Gid:\t1\t2\t0\t0\n" CTXT, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{"Gid before Uid", HEAD, "Gid:\t1\t2\t0\t0\nUid:\t5\t6\t0\t0\n" CTXT, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
	{"NUL in the name", "Name:\tproc\0status\nState:\tR (running)\n", IDS CTXT,
	 0, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 7, 3,
	 sizeof("Name:\tproc\0status\nState:\tR (running)\n") - 1},
	{"one byte under the buffer", HEAD, IDS CTXT, READ_BUF - 1, 0, 0, 1, 0, 0, 1000, 1001, 2000, 2001, 7, 3},
	{"exactly the buffer", HEAD, IDS CTXT, READ_BUF, 0, 0, 1, 0, 1, 1000, 1001, 2000, 2001, 7, 3},
	{"one byte over the buffer", HEAD, IDS CTXT, READ_BUF + 1, 0, 0, 1, 0, 1, 1000, 1001, 2000, 2001, 7, 3},
	{"keys past the buffer", HEAD, IDS CTXT, 6000, 0, 0, 1, 0, 1, 1000, 1001, 2000, 2001, 7, 3},
	{"keys before a long tail", HEAD, IDS CTXT, 0, 6000, 0, 1, 0, 1, 1000, 1001, 2000, 2001, 7, 3},
	{"first read fails", HEAD, IDS CTXT, 0, 0, 1, 1, 0, 1, 1000, 1001, 2000, 2001, 7, 3},
	{"every read fails", HEAD, IDS CTXT, 0, 0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 0},
};

static char status_path[64];
static char record[16384];
static size_t record_len, record_pos;
static int fail_reads; /* reads left to fail; -1: all */
static FILE *served;
static unsigned scans, line_reads;

static ssize_t cookie_read(void *c, char *buf, size_t size)
{
	(void) c;
	if (fail_reads != 0) {
		if (fail_reads > 0) {
			--fail_reads;
		}
		errno = EIO;
		return -1;
	}
	if (size > record_len - record_pos) {
		size = record_len - record_pos;
	}
	memcpy(buf, record + record_pos, size);
	record_pos += size;
	return (ssize_t) size;
}

static int cookie_seek(void *c, off64_t *offset, int whence)
{
	(void) c;
	if (whence != SEEK_SET || *offset < 0 || (size_t) *offset > record_len) {
		return -1;
	}
	record_pos = (size_t) *offset;
	return 0;
}

FILE *__real_fopen(const char *path, const char *mode);
int __real_fclose(FILE *f);
char *__real_sg_f_read_line(FILE *f, char *buf, size_t size, const char *key);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, status_path) == 0) {
		cookie_io_functions_t io = {cookie_read, NULL, cookie_seek, NULL};
		record_pos = 0;
		served = fopencookie(NULL, mode, io);
		return served;
	}
	return __real_fopen(path, mode);
}

int __wrap_fclose(FILE *f)
{
	if (f == served) {
		served = NULL;
	}
	return __real_fclose(f);
}

/* Count the line reader by its own entry point: fortified builds can
 * call __fgets_chk in place of fgets, so wrapping fgets misses it. */
char *__wrap_sg_f_read_line(FILE *f, char *buf, size_t size, const char *key)
{
	if (f == served) {
		++line_reads;
	}
	return __real_sg_f_read_line(f, buf, size, key);
}

/* Count scans of status lines while this record is open; other
 * processes' files go through the same reader. */
int PROC_STATUS_SCANF_WRAPPER(const char *line, const char *format, ...)
{
	if (served != NULL && (strncmp(format, "Uid:", 4) == 0 || strncmp(format, "Gid:", 4) == 0
	                       || strstr(format, "ctxt_switches:") != NULL)) {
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
	pid_t me = getpid();
	int bad = 0;

	snprintf(status_path, sizeof(status_path), "/proc/%d/status", (int) me);
	if (sg_init(0) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: sg_init\n");
		return 1;
	}
	const size_t case_count = sizeof(cases) / sizeof(cases[0]);
	for (size_t run = 0; run < 2 * case_count; run++) {
		size_t i = run % case_count;
		int owned = run >= case_count;
		sg_process_stats *ps;
		const sg_process_stats *row = NULL;
		size_t head_len = cases[i].head_len ? cases[i].head_len : strlen(cases[i].head);
		size_t body_len = strlen(cases[i].body), n = 0;
		long pad = cases[i].pad_before ? cases[i].pad_before : cases[i].pad_after;

		memcpy(record, cases[i].head, head_len);
		record_len = head_len;
		if (pad > 0) {
			/* One filler line sized so the file is exactly pad bytes. */
			long fill = pad - (long) (head_len + body_len) - 8;
			char *at;
			if (fill < 0 || (size_t) pad > sizeof(record)) {
				fprintf(stderr, "FAIL: %s: bad pad\n", cases[i].label);
				return 1;
			}
			if (cases[i].pad_after) {
				memcpy(record + record_len, cases[i].body, body_len);
				record_len += body_len;
			}
			at = record + record_len;
			memcpy(at, "Filler:\t", 8);
			memset(at + 8, 'x', (size_t) fill - 1);
			at[8 + fill - 1] = '\n';
			record_len += 8 + (size_t) fill;
			if (cases[i].pad_before) {
				memcpy(record + record_len, cases[i].body, body_len);
				record_len += body_len;
			}
			if (record_len != (size_t) pad) {
				fprintf(stderr, "FAIL: %s: built %zu bytes, wanted %ld\n", cases[i].label, record_len, pad);
				return 1;
			}
		}
		else {
			memcpy(record + record_len, cases[i].body, body_len);
			record_len += body_len;
		}
		fail_reads = cases[i].fail_reads;
		scans = line_reads = 0;
		ps = owned ? sg_get_process_stats_r(&n) : sg_get_process_stats(&n);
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
		if ((line_reads > 0) != cases[i].line_reader) {
			fprintf(stderr, "FAIL: %s: expected the %s reader, got %u line reads\n",
			        cases[i].label, cases[i].line_reader ? "line" : "whole-file", line_reads);
			bad = 1;
		}
		if (!cases[i].present) {
			if (row != NULL) {
				fprintf(stderr, "FAIL: %s: row should be left out\n", cases[i].label);
				bad = 1;
			}
			if (owned)
				sg_free_process_stats(ps);
			continue;
		}
		if (row == NULL) {
			fprintf(stderr, "FAIL: %s: no row for this process\n", cases[i].label);
			bad = 1;
			if (owned)
				sg_free_process_stats(ps);
			continue;
		}
		if (row->uid != cases[i].uid || row->euid != cases[i].euid
		    || row->gid != cases[i].gid || row->egid != cases[i].egid
		    || row->voluntary_context_switches != cases[i].vol
		    || row->involuntary_context_switches != cases[i].invol
		    || row->context_switches != cases[i].vol + cases[i].invol) {
			fprintf(stderr, "FAIL: %s: uid %u euid %u gid %u egid %u voluntary %llu involuntary %llu total %llu\n",
			        cases[i].label, (unsigned) row->uid, (unsigned) row->euid,
			        (unsigned) row->gid, (unsigned) row->egid,
			        row->voluntary_context_switches, row->involuntary_context_switches,
			        row->context_switches);
			bad = 1;
		}
		if (owned)
			sg_free_process_stats(ps);
	}
	sg_shutdown();
	if (!bad) {
		puts("PASS: Linux /proc/PID/status fields match on the whole-file, line and scanf paths");
	}
	return bad;
}
