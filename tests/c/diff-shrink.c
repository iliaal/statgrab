/* Linux-only regression driver for libstatgrab's diff vectors: serves a
 * crafted /proc/net/dev through --wrap=fopen so the interface count can
 * shrink from above 32 to below it between two diff polls, then drop to
 * zero and grow back to one. It also serves a repeated name, lowers some
 * counters, and counts the name comparisons of a poll through --wrap=strcmp. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

#define TOTAL 40

static const int survivors[] = { 0, 10, 33, 38, 39 };
#define SURVIVORS (sizeof(survivors) / sizeof(survivors[0]))

static char proc_net_dev[65536];
static int serving;

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (serving && strcmp(path, "/proc/net/dev") == 0) {
		return fmemopen(proc_net_dev, strlen(proc_net_dev), "r");
	}
	return __real_fopen(path, mode);
}

int __real_strcmp(const char *a, const char *b);
static unsigned long name_compares;

int __wrap_strcmp(const char *a, const char *b)
{
	if (strncmp(a, "if", 2) == 0 && strncmp(b, "if", 2) == 0) {
		name_compares++;
	}
	return __real_strcmp(a, b);
}

static int is_survivor(int idx)
{
	for (size_t k = 0; k < SURVIVORS; k++) {
		if (survivors[k] == idx) {
			return 1;
		}
	}
	return 0;
}

enum serve_set { SERVE_ALL, SERVE_SURVIVORS, SERVE_NONE, SERVE_FIRST };

static void serve(enum serve_set set, unsigned long long bump)
{
	size_t off = 0;
	int n;

	n = snprintf(proc_net_dev, sizeof(proc_net_dev),
		"Inter-|   Receive                                                |  Transmit\n"
		" face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n");
	off = (size_t)n;
	for (int i = 0; i < TOTAL; i++) {
		if (set == SERVE_NONE || (set == SERVE_FIRST && i != 0)
		    || (set == SERVE_SURVIVORS && !is_survivor(i))) {
			continue;
		}
		n = snprintf(proc_net_dev + off, sizeof(proc_net_dev) - off,
			"if%d: %llu 10 0 0 0 0 0 0 %llu 10 0 0 0 0 0 0\n",
			i, 1000 + i + bump, 2000 + i + bump);
		if (n < 0 || (size_t)n >= sizeof(proc_net_dev) - off) {
			fprintf(stderr, "FAIL: /proc/net/dev buffer too small\n");
			exit(1);
		}
		off += (size_t)n;
	}
	serving = 1;
}

static void serve_rows(const char *const names[], const unsigned long long rx[], size_t rows)
{
	size_t off = (size_t)snprintf(proc_net_dev, sizeof(proc_net_dev), "heading\nheading\n");

	for (size_t i = 0; i < rows; i++) {
		off += (size_t)snprintf(proc_net_dev + off, sizeof(proc_net_dev) - off,
			"%s: %llu 10 0 0 0 0 0 0 %llu 10 0 0 0 0 0 0\n", names[i], rx[i], rx[i]);
	}
	serving = 1;
}

/* Polls twice and checks each row's difference against want. */
static int check_rows(const char *tag, const char *const last_names[], const unsigned long long last[],
		      size_t last_rows, const char *const names[], const unsigned long long now[],
		      const unsigned long long want[], size_t rows)
{
	size_t n = 0;
	int bad = 0;

	serve_rows(last_names, last, last_rows);
	sg_get_network_io_stats(&n);
	serve_rows(names, now, rows);
	sg_network_io_stats *s = sg_get_network_io_stats_diff(&n);
	if (s == NULL || n != rows) {
		printf("FAIL: %s entries=%zu, want %zu\n", tag, s ? n : 0, rows);
		return 1;
	}
	for (size_t i = 0; i < rows; i++) {
		if (__real_strcmp(s[i].interface_name, names[i]) != 0
		    || s[i].rx != want[i] || s[i].tx != want[i]) {
			printf("FAIL: %s row %zu %s rx=%llu tx=%llu, want %s %llu\n", tag, i,
			       s[i].interface_name, s[i].rx, s[i].tx, names[i], want[i]);
			bad = 1;
		}
	}
	return bad;
}

static int check(const char *tag, const sg_network_io_stats *s, size_t n,
		 size_t want_n, unsigned long long want_delta)
{
	int bad = 0;

	if (s == NULL && (want_n != 0 || sg_get_error() != SG_ERROR_NONE)) {
		printf("FAIL: %s returned NULL (%s)\n", tag, sg_str_error(sg_get_error()));
		return 1;
	}
	if (s == NULL) {
		n = 0;
	}
	if (n != want_n) {
		printf("FAIL: %s entries=%zu, want %zu\n", tag, n, want_n);
		return 1;
	}
	for (size_t i = 0; i < n; i++) {
		if (s[i].rx != want_delta || s[i].tx != want_delta) {
			printf("FAIL: %s %s rx=%llu tx=%llu, want %llu\n", tag,
			       s[i].interface_name ? s[i].interface_name : "(null)",
			       s[i].rx, s[i].tx, want_delta);
			bad = 1;
		}
	}
	return bad;
}

int main(void)
{
	sg_network_io_stats *s;
	size_t n = 0;
	int bad = 0;

	if (sg_init(1) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: sg_init\n");
		return 1;
	}

	serve(SERVE_ALL, 0);
	s = sg_get_network_io_stats_diff(&n);
	if (s == NULL || n != TOTAL) {
		printf("FAIL: seed diff entries=%zu, want %d\n", n, TOTAL);
		bad = 1;
	}

	serve(SERVE_ALL, 100);
	name_compares = 0;
	s = sg_get_network_io_stats_diff(&n);
	bad |= check("full diff", s, n, TOTAL, 100);
	/* Rows in the same order need one name comparison each. */
	if (name_compares != TOTAL) {
		printf("FAIL: full diff compared %lu names, want %d\n", name_compares, TOTAL);
		bad = 1;
	}

	serve(SERVE_SURVIVORS, 107);
	s = sg_get_network_io_stats_diff(&n);
	bad |= check("shrunk diff", s, n, SURVIVORS, 7);

	/* An empty refresh used to leave the diff pointing at a freed vector,
	 * and the zero-item vector created next claimed room for one item. */
	serve(SERVE_NONE, 0);
	s = sg_get_network_io_stats_diff(&n);
	bad |= check("empty diff", s, n, 0, 0);

	serve(SERVE_NONE, 0);
	s = sg_get_network_io_stats_diff(&n);
	bad |= check("second empty diff", s, n, 0, 0);

	serve(SERVE_FIRST, 200);
	s = sg_get_network_io_stats_diff(&n);
	if (s == NULL || n != 1 || s[0].rx != 1200 || s[0].tx != 2200) {
		printf("FAIL: regrown diff entries=%zu, want 1 row of totals\n", s ? n : 0);
		bad = 1;
	}

	serve(SERVE_FIRST, 205);
	s = sg_get_network_io_stats_diff(&n);
	bad |= check("one-item diff", s, n, 1, 5);

#define ROWS(a) (sizeof(a) / sizeof((a)[0]))
	{
		/* The nth row of a repeated name pairs with its nth last row. */
		static const char *const twice[] = { "if0", "if0", "if1" };
		static const char *const thrice[] = { "if0", "if0", "if1", "if0" };
		static const char *const once[] = { "if1", "if0" };
		static const unsigned long long last[] = { 1000, 5000, 70 };
		static const unsigned long long now[] = { 1003, 5011, 90, 40 };
		static const unsigned long long same[] = { 3, 11, 20 };
		static const unsigned long long more[] = { 3, 11, 20, 40 };
		static const unsigned long long fewer_now[] = { 90, 1003 };
		static const unsigned long long fewer[] = { 20, 3 };

		bad |= check_rows("repeated name", twice, last, ROWS(twice), twice, now, same, ROWS(twice));
		bad |= check_rows("added repeat", twice, last, ROWS(twice), thrice, now, more, ROWS(thrice));
		bad |= check_rows("lost repeat", twice, last, ROWS(twice), once, fewer_now, fewer, ROWS(once));
	}
	{
		/* Reordered rows, with one new name first and one name gone. */
		static const char *const before[] = { "if0", "if1", "if2", "if3" };
		static const char *const after[] = { "if9", "if3", "if0", "if2" };
		static const unsigned long long last[] = { 100, 200, 300, 400 };
		static const unsigned long long now[] = { 55, 404, 101, 303 };
		static const unsigned long long want[] = { 55, 4, 1, 3 };

		bad |= check_rows("reordered", before, last, ROWS(before), after, now, want, ROWS(after));
	}
	{
		/* A lower counter restarted, so its new value is the difference.
		 * Where long has 32 bits, one below 4 GiB may have wrapped instead. */
		static const char *const names[] = { "if0", "if1", "if2", "if3", "if4", "if5" };
		static const unsigned long long last[] =
			{ 1000, 50000, 4294967295ULL, 4294967296ULL, 9000000000ULL, 7 };
		static const unsigned long long now[] = { 1000, 49999, 5, 5, 1200, 0 };
		static const unsigned long long restarted[] = { 0, 49999, 5, 5, 1200, 0 };
		static const unsigned long long wrapped[] =
			{ 0, 4294967295ULL, 6, 5, 1200, 4294967289ULL };

		bad |= check_rows("lower counter", names, last, ROWS(names), names, now,
				  sizeof(long) == 4 ? wrapped : restarted, ROWS(names));
	}

	sg_shutdown();

	if (!bad) {
		printf("OK: %d -> %zu -> 0 -> 1 interfaces\n", TOTAL, SURVIVORS);
	}
	return bad;
}
