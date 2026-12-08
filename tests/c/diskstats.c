/* Check the public Linux disk totals reader against a fixed /proc snapshot. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <statgrab.h>

#define ORDINARY "   7 0 loop0 20 2 41 5 11 3 73 7 0 7 12\n"
#define GLUED_MINOR "7 2disk0 20 2 41 5 11 3 73\n"
#define WIDE_READ "7 3 wide-read 20 2 18446744073709551615 5 11 3 73\n"
#define WIDE_WRITE "7 4 wide-write 20 2 41 5 11 3 18446744073709551615\n"

static char diskstats[] =
	ORDINARY GLUED_MINOR WIDE_READ WIDE_WRITE
	"259\t1 nvme0n1p1 123456789012 0 4294967296 17 11 0 8589934593 20\n"
	"253 7 dm-7 11 0 00000000000000000093 5 44 0 00000000000000000217\n"
	"   7 1 incomplete 11\n";

FILE *__real_fopen(const char *path, const char *mode);

FILE *__wrap_fopen(const char *path, const char *mode)
{
	if (strcmp(path, "/proc/diskstats") == 0) {
		return fmemopen(diskstats, sizeof(diskstats) - 1, mode);
	}
	return __real_fopen(path, mode);
}

static const struct {
	const char *line, *label;
	unsigned calls;
} paths[] = {
	{ORDINARY, "ordinary row", 0},
	{GLUED_MINOR, "missing minor/name separator", 1},
	{WIDE_READ, "20-digit read sectors", 1},
	{WIDE_WRITE, "20-digit write sectors", 1},
};
static unsigned fallback_calls[sizeof(paths) / sizeof(paths[0])];

/* Both parsers can return identical values; observe the fallback itself. */
int DISKSTATS_SCANF_WRAPPER(const char *line, const char *format, ...)
{
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
		if (strcmp(line, paths[i].line) == 0)
			++fallback_calls[i];
	}
	va_list args;
	va_start(args, format);
	int parsed = vsscanf(line, format, args);
	va_end(args);
	return parsed;
}

int main(void)
{
	static const struct {
		const char *name;
		unsigned long long reads, writes;
	} expected[] = {
		{"loop0", 41, 73},
		{"disk0", 41, 73},
		{"wide-read", 18446744073709551615ULL, 73},
		{"wide-write", 41, 18446744073709551615ULL},
		{"nvme0n1p1", 4294967296ULL, 8589934593ULL},
		{"dm-7", 93, 217},
	};
	const size_t expected_count = sizeof(expected) / sizeof(expected[0]);
	size_t count = 0;
	int bad = 0;

	if (sg_init(1) != SG_ERROR_NONE) {
		fprintf(stderr, "FAIL: sg_init\n");
		return 1;
	}
	const sg_disk_io_stats *rows = sg_get_disk_io_stats(&count);
	if (!rows || count != expected_count) {
		fprintf(stderr, "FAIL: returned %zu disk rows, expected %zu\n", count, expected_count);
		bad = 1;
	} else {
		for (size_t i = 0; i < count; ++i) {
			if (strcmp(rows[i].disk_name, expected[i].name) != 0 ||
			    rows[i].read_bytes != expected[i].reads * 512 ||
			    rows[i].write_bytes != expected[i].writes * 512) {
				fprintf(stderr, "FAIL: disk row %zu has unexpected name or counters\n", i);
				bad = 1;
			}
		}
	}
	for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
		if (fallback_calls[i] != paths[i].calls) {
			fprintf(stderr, "FAIL: %s: expected %u scanf calls, got %u\n",
			        paths[i].label, paths[i].calls, fallback_calls[i]);
			bad = 1;
		}
	}
	sg_shutdown();
	if (!bad) {
		puts("PASS: Linux disk rows preserve names and counters on the expected parser path");
	}
	return bad;
}
