/* Inject a name-copy failure in both Linux network counter parsing paths. */
#define _GNU_SOURCE
#include <errno.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <statgrab.h>

#ifndef NET_FOPEN
#define NET_FOPEN fopen
#endif
#define CAT2(a,b) a##b
#define CAT(a,b) CAT2(a,b)
#define WRAP(f) CAT(__wrap_,f)
#define REAL(f) CAT(__real_,f)

static char input[4096];
static FILE *fixture;
static int armed, fail_at, hit, copies, opened, closed;
static unsigned long long sample;
enum { ROWS = 18 };

FILE *REAL(NET_FOPEN)(const char *, const char *);
int __real_fclose(FILE *);
char *__real_strndup(const char *, size_t);

static void build_name(char *name, size_t size, int i)
{
	/* The @ name uses the regex fallback, ordinary names use the scanner. */
	snprintf(name, size, i == 1 ? "if%d@peer" : "if%d", i);
}

FILE *WRAP(NET_FOPEN)(const char *path, const char *mode)
{
	if (!armed || strcmp(path, "/proc/net/dev"))
		return REAL(NET_FOPEN)(path, mode);
	size_t at = (size_t)snprintf(input, sizeof(input), "heading\nheading\n");
	for (int i = 0; i < ROWS; ++i) {
		char name[32];
		build_name(name, sizeof(name), i);
		int n = snprintf(input + at, sizeof(input) - at,
			"%s: %llu 10 0 0 0 0 0 0 %llu 20 0 0 0 0 0 0\n",
			name, sample + i, 2 * sample + i);
		if (n < 0 || (size_t)n >= sizeof(input) - at)
			abort();
		at += (size_t)n;
	}
	fixture = fmemopen(input, at, "r");
	if (!fixture)
		abort();
	++opened;
	copies = 0;
	return fixture;
}

char *__wrap_strndup(const char *s, size_t len)
{
	if (fixture && ++copies == fail_at) {
		++hit;
		errno = ENOMEM;
		return NULL;
	}
	return __real_strndup(s, len);
}

int __wrap_fclose(FILE *f)
{
	int selected = f == fixture;
	if (selected) {
		fixture = NULL;
		++closed;
	}
	int rc = __real_fclose(f);
	if (selected)
		errno = EIO; /* Cleanup must not overwrite the captured allocation errno. */
	return rc;
}

static int valid(const sg_network_io_stats *rows, size_t count,
                 unsigned long long rx_base, unsigned long long tx_base, int indexed)
{
	if (!rows || count != ROWS)
		return 0;
	for (size_t i = 0; i < count; ++i) {
		char name[32];
		build_name(name, sizeof(name), (int)i);
		/* Sorted diff samples need not preserve the original file order. */
		const sg_network_io_stats *row = NULL;
		for (size_t j = 0; j < count; ++j) {
			if (rows[j].interface_name && !strcmp(rows[j].interface_name, name)) {
				row = &rows[j];
				break;
			}
		}
		if (!row || row->rx != rx_base + (indexed ? i : 0) ||
				row->tx != tx_base + (indexed ? i : 0))
			return 0;
	}
	return 1;
}

int main(int argc, char **argv)
{
	if (argc != 3)
		return 2;
	int api = atoi(argv[1]);
	int fault = atoi(argv[2]);
	if (api < 0 || api > 3 || !setlocale(LC_ALL, "") || sg_init(1) != SG_ERROR_NONE)
		return 2;
	armed = 1;
	sample = 100;
	size_t count = 99;
	if (api != 3) {
		const sg_network_io_stats *initial = sg_get_network_io_stats(&count);
		if (!valid(initial, count, 100, 200, 1))
			return 2;
	}
	sample = 200;
	fail_at = fault;
	count = 99;
	sg_network_io_stats *rows;
	if (api == 0)
		rows = sg_get_network_io_stats(&count);
	else if (api == 1)
		rows = sg_get_network_io_stats_r(&count);
	else
		rows = sg_get_network_io_stats_diff(&count);
	size_t returned_count = count;
	sg_error error = sg_get_error();
	int saved_errno = sg_get_error_errno();
	int ok = !fixture && opened == closed;
	if (fault)
		ok &= hit == 1 && !rows && !count && error == SG_ERROR_MALLOC && saved_errno == ENOMEM;
	else {
		int diff = api == 2;
		ok &= !hit && error == SG_ERROR_NONE &&
			valid(rows, count, diff ? 100 : 200, diff ? 200 : 400, !diff);
	}
	if (api == 1 && rows)
		sg_free_stats_buf(rows);

	/* Don't feed the known-invalid base sample into a subsequent comparator. */
	if (!ok) {
		fprintf(stderr, "FAIL api=%d fault=%d count=%zu err=%d errno=%d hit=%d\n",
			api, fault, count, error, saved_errno, hit);
		sg_shutdown();
		return 1;
	}

	/* On a failed borrowed sample there is no valid baseline. An owned
	 * failure must not discard the independent successful borrowed sample. */
	fail_at = 0;
	sample = 300;
	count = 99;
	rows = sg_get_network_io_stats_diff(&count);
	int fresh = fault && api != 1;
	unsigned long long previous = api == 1 ? 100 : 200;
	ok = !fixture && opened == closed && sg_get_error() == SG_ERROR_NONE &&
		valid(rows, count, fresh ? 300 : 300 - previous,
			fresh ? 600 : 2 * (300 - previous), fresh);
	if (ok) {
		sample = 400;
		rows = sg_get_network_io_stats_diff(&count);
		ok = sg_get_error() == SG_ERROR_NONE && valid(rows, count, 100, 200, 0);
	}
	printf("%s api=%d fault=%d returned=%zu recovered=%zu err=%d errno=%d hit=%d opened=%d closed=%d\n",
		ok ? "PASS" : "FAIL", api, fault, returned_count, count, error, saved_errno, hit, opened, closed);
	sg_shutdown();
	return !ok;
}
