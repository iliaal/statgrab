/* Replay conventional Linux network counters and distinguish regex fallback. */
#define _GNU_SOURCE
#include <locale.h>
#include <regex.h>
#include <stdio.h>
#include <string.h>
#include <statgrab.h>

static char netdev[] =
	"Inter-| Receive | Transmit\n"
	" face |bytes packets errs drop fifo frame compressed multicast|bytes packets errs drop fifo colls carrier compressed\n"
	"    lo: 11 12 13 0 0 0 0 0 21 22 23 0 0 24 0 0\n"
	" veth6.3:\t4294967296 002 3 0 0 0 0 0 8589934593 6 7 0 0 8 0 0\n"
	" BOND_0-1: 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n"
	" uplink@peer: 31 32 33 0 0 0 0 0 41 42 43 0 0 44 0 0\n"
	" vlan2: 51 52 53\v0 0 0 0 0 61 62 63 0 0 64 0 0\n"
	" edge0: 999999999999999999 2 3 4 5 6 7 8 9223372036854775807 10 11 12 13 14 15 16\n"
	" edge1: 18446744073709551616 000000000000000000004 3 4 5 6 7 8 9 10 11 12 13 14 15 16\n"
	" badsep: 1 2 3x4 5 6 7 8 9 10 11 12 13 14 15 16\n"
	" short: 1 2 3 4 5 6 7 8 9 10 11 12 13\n";
static unsigned tried_plain, tried_name, tried_separator, tried_badsep, tried_short;

FILE *__real_fopen(const char *path, const char *mode);
FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/net/dev") == 0)
		return fmemopen(netdev, sizeof(netdev) - 1, mode);
	return __real_fopen(path, mode);
}

int __real_sg_regexec(const regex_t *, const char *, size_t, regmatch_t [], int);
int __wrap_sg_regexec(const regex_t *re, const char *s, size_t n, regmatch_t m[], int flags)
{
	if (strstr(s, "lo:") || strstr(s, "veth6.3:") || strstr(s, "BOND_0-1:") ||
	    strstr(s, "edge0:") || strstr(s, "edge1:"))
		++tried_plain;
	if (strstr(s, "uplink@peer:"))
		++tried_name;
	if (strstr(s, "vlan2:"))
		++tried_separator;
	if (strstr(s, "badsep:"))
		++tried_badsep;
	if (strstr(s, "short:"))
		++tried_short;
	return __real_sg_regexec(re, s, n, m, flags);
}

int main(void)
{
	static const struct {
		const char *name;
		unsigned long long values[7];
	} expected[] = {
		{"lo", {11, 12, 13, 21, 22, 23, 24}},
		{"veth6.3", {4294967296ULL, 2, 3, 8589934593ULL, 6, 7, 8}},
		{"BOND_0-1", {1, 2, 3, 9, 10, 11, 14}},
		{"uplink@peer", {31, 32, 33, 41, 42, 43, 44}},
		{"vlan2", {51, 52, 53, 61, 62, 63, 64}},
		{"edge0", {999999999999999999ULL, 2, 3, 9223372036854775807ULL, 10, 11, 14}},
		/* Preserve the existing glibc atoll result for a counter beyond LLONG_MAX. */
		{"edge1", {9223372036854775807ULL, 4, 3, 9, 10, 11, 14}},
	};
	size_t count = 0;
	int bad = 0;
	if (!setlocale(LC_ALL, "") || sg_init(1) != SG_ERROR_NONE)
		return 1;
	const sg_network_io_stats *rows = sg_get_network_io_stats(&count);
	if (rows == NULL || count != sizeof(expected) / sizeof(expected[0])) {
		fprintf(stderr, "FAIL: expected %zu interface rows; got %zu\n",
			sizeof(expected) / sizeof(expected[0]), count);
		bad = 1;
	} else {
		for (size_t i = 0; i < count; ++i) {
			unsigned long long actual[] = {rows[i].rx, rows[i].ipackets, rows[i].ierrors,
				rows[i].tx, rows[i].opackets, rows[i].oerrors, rows[i].collisions};
			if (!rows[i].interface_name || strcmp(rows[i].interface_name, expected[i].name) ||
					memcmp(actual, expected[i].values, sizeof(actual))) {
				fprintf(stderr, "FAIL: interface row %zu changed\n", i);
				bad = 1;
			}
		}
	}
	if (tried_plain != 0 || tried_name != 1 || tried_separator != 1 ||
			tried_badsep != 1 || tried_short != 1) {
		fprintf(stderr, "FAIL: regex paths plain=%u name=%u separator=%u badsep=%u short=%u\n",
				tried_plain, tried_name, tried_separator, tried_badsep, tried_short);
		bad = 1;
	}
	sg_shutdown();
	if (!bad)
		puts("PASS: Linux network counters and fallback paths");
	return bad;
}
